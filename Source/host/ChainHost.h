#pragma once
#include "../dsp/Engine.h"
#include "PluginCatalog.h"

namespace stsplit
{

/** Hosts the user's plug-ins: one serial chain of up to kMaxSlots instances per band.

    Source of truth = apvts.state:
        CHAINS
          BAND (kMaxBands of them, in order; those from `num_bands` on are kept but not loaded)
            SLOT uid="…" bypass="0" state="<base64 plug-in state>"
              PLUGIN …            (juce::PluginDescription XML)
    Every edit (add / remove / move / replace / bypass) is an undoable change of that tree, and a reconciler turns
    the tree into live instances: so undo/redo, presets, A/B and session restore all work the same way. Instances
    whose SLOT uid survives a change are kept (moving a plug-in between bands keeps it running); a whole-state
    replacement (preset, A/B, session) also re-applies each plug-in's saved state. Plug-in states are written back
    into the tree when the host saves, before a slot is removed, and about once a second for plug-ins that reported
    changes.

    The host is told of what the user changes in a plug-in, once it has come to rest, and of nothing else that happens in there. An
    edit is a parameter that changes while the plug-in says the user holds it (its gesture), or anything it reports while the
    user is at work in its window (Listener::isUserIn), such as a preset that is picked there. The state of such a plug-in is
    written as an edit, and the shell tells the host if it is another one than before; all others are written quietly.

    Adding or removing a split moves whole BANDs up or down (insertBand / removeBand), so their plug-ins keep running.
    The parameters move with them: AudioScope::canTakeSettings keeps the audio thread on its previous settings from the
    first change of such an edit (or its undo) until the chains are in their new places, so both arrive in the same block.

    Audio: the audio thread runs a published snapshot of the chains under a try-lock (never blocks; if an edit holds
    the lock for its pointer swap the engine substitutes the aligned dry band for that block). Removed instances are
    destroyed only after the swap, so the audio thread never touches a dead plug-in; closePlugin (PluginCloser.h) does
    it. Band latency = sum of the active plug-ins' latencies; the engine aligns bands and the processor reports the
    maximum to the host.

    Threads: editing / queries / listeners on the message thread; prepare / release from the host (not concurrently
    with processing); AudioScope on the audio thread; the state may be replaced on any thread. */
class ChainHost : private juce::ValueTree::Listener, private juce::AsyncUpdater, private juce::Timer
{
public:
    ChainHost (juce::AudioProcessor& owner, juce::AudioProcessorValueTreeState&, juce::UndoManager&);
    ~ChainHost() override;

    static inline const juce::Identifier chainsType { "CHAINS" }, bandType { "BAND" }, slotType { "SLOT" },
                                         pluginType { "PLUGIN" }, uidProp { "uid" }, bypassProp { "bypass" },
                                         stateProp { "state" };

    PluginCatalog& getCatalog() noexcept { return *catalog; }

    //==============================================================================
    void prepare (double sampleRate, int maxBlockSize, int numChannels);
    void release();
    void setNonRealtime (bool) noexcept;

    //==============================================================================
    // Editing: message thread, undoable.
    bool canAdd (int band) const;
    /** Inserts a plug-in at `index` (clamped) of `band`. Returns the new slot's uid (empty if the band is full). */
    juce::String addPlugin (int band, int index, const juce::PluginDescription&);
    void removeSlot (const juce::String& uid);
    /** Moves a slot to `toIndex` in `toBand` (index in the target list before the move, like a drop position). */
    void moveSlot (const juce::String& uid, int toBand, int toIndex);
    void replacePlugin (const juce::String& uid, const juce::PluginDescription&);
    void setSlotBypassed (const juce::String& uid, bool);

    // The chains' part of adding / removing a split, inside the caller's undo transaction. The caller sets the
    // parameters in between: with the chains first and last, undo and redo both start with them too.
    /** Makes room for an empty band at `band`; the chains from there on move up. Then set the parameters, then finishInsertBand(). */
    void insertBand (int band);
    void finishInsertBand();
    /** Before the parameters are set; then removeBand() drops the band with its plug-ins and the chains above move down. */
    void prepareRemoveBand();
    void removeBand (int band);
    /** The number of bands changed by itself (host, undo, preset): loads or unloads what that takes. */
    void numBandsChanged();

    //==============================================================================
    enum class Status { loading, ready, failed };
    struct SlotInfo
    {
        juce::String uid, name, manufacturer, format, error;
        Status status = Status::loading;
        bool bypassed = false;
        int latencySamples = 0;
    };
    std::vector<SlotInfo> getSlots (int band) const;
    int getNumSlots (int band) const;
    /** Band of a slot, or -1. */
    int findBand (const juce::String& uid) const;
    /** The live instance of a slot (null while loading or if it failed). Message thread. */
    juce::AudioPluginInstance* getInstance (const juce::String& uid) const;
    juce::PluginDescription getDescription (const juce::String& uid) const;
    /** Peak output level (linear, loudest channel) of a running slot since the last call; 0 if it is bypassed, loading
        or missing, or if nothing was processed since. It is the slot's own output, before the band's Mix and Level.
        Message thread; one reader (the insert stacks' meters). */
    float readSlotPeak (const juce::String& uid) noexcept;

    int getBandLatency (int band) const noexcept { return bandLatency[(size_t) band].load (std::memory_order_relaxed); }
    int getTotalLatency() const noexcept;
    double getTailSeconds() const noexcept { return tailSeconds.load (std::memory_order_relaxed); }

    /** Writes the plug-ins' current states into the tree (message thread). */
    void flushStates (bool onlyChanged = false);
    /** Applies pending tree changes now instead of on the next message-loop tick. */
    void handlePendingChanges() { handleUpdateNowIfNeeded(); }

    //==============================================================================
    struct Listener
    {
        virtual ~Listener() = default;
        /** Slots, their status or latency changed. */
        virtual void chainsChanged() {}
        /** Called just before a slot's instance is destroyed: drop its editor now. */
        virtual void slotRemoved (const juce::String& uid) { juce::ignoreUnused (uid); }
        /** Whether the user is clicking or typing in this plug-in's window right now: what it reports then is an edit. Asked
            for each report of a plug-in that comes on the message thread, so it has to be quick. */
        virtual bool isUserIn (const juce::String& uid) const { juce::ignoreUnused (uid); return false; }
    };
    void addListener (Listener* l)    { listeners.add (l); }
    void removeListener (Listener* l) { listeners.remove (l); }

    /** Called (message thread, or the thread calling prepare) when the total latency changes. */
    std::function<void()> onLatencyChanged;

    //==============================================================================
    /** Audio-thread access for one block: try-locks the chain snapshot for its lifetime. */
    class AudioScope : public BandProcessor
    {
    public:
        AudioScope (ChainHost&, juce::AudioPlayHead*) noexcept;
        ~AudioScope() override;
        int getBandLatency (int band) const noexcept override;
        bool processBand (int band, juce::AudioBuffer<float>&, int numSamples) noexcept override;
        bool isBandEmpty (int band) const noexcept override { return locked && host.live.count[(size_t) band] == 0; }
        /** False while chains and parameters are being moved to other bands: keep the previous settings for this block. */
        bool canTakeSettings() const noexcept { return locked && ! host.bandsMoving; }

    private:
        ChainHost& host;
        juce::AudioPlayHead* playHead;
        const bool locked;
        JUCE_DECLARE_NON_COPYABLE (AudioScope)
    };

private:
    struct Slot;

    juce::AudioProcessor& owner;
    juce::AudioProcessorValueTreeState& apvts;
    juce::UndoManager& undo;
    std::atomic<float>* const numBands;
    juce::SharedResourcePointer<PluginCatalog> catalog;
    juce::ListenerList<Listener> listeners;

    // Message-thread structure (structureLock guards it against prepare / release on host threads).
    std::array<std::vector<std::unique_ptr<Slot>>, kMaxBands> bands;
    juce::CriticalSection structureLock;

    // Audio snapshot (audioLock).
    struct Live
    {
        std::array<std::array<Slot*, kMaxSlots>, kMaxBands> slots {};
        std::array<int, kMaxBands> count {}, latency {};
    };
    Live live;
    bool bandsMoving = false;
    juce::CriticalSection audioLock;
    juce::MidiBuffer midi;

    std::array<std::atomic<int>, kMaxBands> bandLatency {};
    std::atomic<double> tailSeconds { 0.0 };
    int lastTotalLatency = 0;

    double sampleRate = 44100.0;
    int blockSize = 512, numChannels = 2;
    bool prepared = false;
    std::atomic<bool> nonRealtime { false };

    std::atomic<bool> reconcilePending { false }, fullReloadPending { false }, latencyDirty { false };
    int loadedBands = kMinBands;   // as of the last reconcile

    // Tree. The host may restore a session on a thread of its own, and JUCE exchanges `apvts.state` there: the message thread must never
    // read that member. It works on `state`, a second handle to the same tree, which takeState() exchanges under a lock, together with
    // `fullReloadPending`: until the next reconcile the plug-ins' own settings are older than the tree.
    juce::ValueTree state;
    juce::CriticalSection stateLock;   // held for the exchange only
    std::atomic<int> ignoringTreeChanges { 0 };
    struct IgnoreTreeChanges
    {
        explicit IgnoreTreeChanges (ChainHost& h) noexcept : host (h) { ++host.ignoringTreeChanges; }
        ~IgnoreTreeChanges() { --host.ignoringTreeChanges; }
        ChainHost& host;
        JUCE_DECLARE_NON_COPYABLE (IgnoreTreeChanges)
    };

    void takeState (juce::ValueTree);
    int getNumBands() const noexcept { return juce::jlimit (kMinBands, kMaxBands, juce::roundToInt (numBands->load (std::memory_order_relaxed))); }
    bool isBand (int band) const noexcept { return juce::isPositiveAndBelow (band, getNumBands()); }
    juce::ValueTree getChainsTree() const;
    juce::ValueTree getBandTree (int band) const;
    juce::ValueTree findSlotTree (const juce::String& uid) const;
    static bool isInChains (const juce::ValueTree&);

    // Reconcile / load
    void reconcile (bool fullReload);
    void startLoad (Slot&, const juce::ValueTree& slotTree);
    void finishLoad (const juce::String& uid, int generation, std::unique_ptr<juce::AudioPluginInstance>, const juce::String& error);
    void prepareInstance (Slot&);
    void applySavedState (Slot&, const juce::ValueTree& slotTree);
    void flushSlot (Slot&);
    void flushEdits();
    Slot* findSlot (const juce::String& uid) const;
    void publish (bool bandsInPlace = false);
    void notifyChanged();
    static void processSlot (Slot&, juce::AudioBuffer<float>&, int numSamples, juce::MidiBuffer&, juce::AudioPlayHead*) noexcept;

    // ValueTree::Listener
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override;
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override;
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override;
    void valueTreeRedirected (juce::ValueTree&) override;
    void scheduleReconcile();
    void holdSettings();

    void handleAsyncUpdate() override;
    void timerCallback() override
    {
        flushEdits();
        flushStates (true);
    }
    juce::TimedCallback editsRest { [this] { flushEdits(); } };   // sooner than the timer, while there are edits

    JUCE_DECLARE_WEAK_REFERENCEABLE (ChainHost)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChainHost)
};

} // namespace stsplit
