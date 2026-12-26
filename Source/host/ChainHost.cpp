#include "ChainHost.h"
#include "PluginCloser.h"

namespace stsplit
{

//==============================================================================
struct ChainHost::Slot : juce::AudioProcessorListener
{
    static constexpr int restMs = 250;           // without a change for so long, an edit has come to rest

    explicit Slot (ChainHost& h) : host (h) {}
    ~Slot() override
    {
        if (instance != nullptr) instance->removeListener (this);
        closePlugin (std::move (instance));
    }

    ChainHost& host;
    juce::String uid;
    juce::PluginDescription desc;
    std::unique_ptr<juce::AudioPluginInstance> instance;
    Status status = Status::loading;
    juce::String error;
    bool bypassed = false, instancePrepared = false;
    int latency = 0, inChannels = 0, outChannels = 0, loadGeneration = 0;
    juce::AudioBuffer<float> scratch;
    std::atomic<bool> stateChanged { false };
    std::atomic<bool> edited { false };          // by the user, and the host doesn't know yet
    std::atomic<double> lastEdit { 0.0 };        // ms
    std::atomic<int> held { -1 };                // the parameter the user has hold of
    std::atomic<float> peak { 0.0f };   // of the output, since the last readSlotPeak

    /** Audio thread. Retries only when readSlotPeak took the value at the same moment. */
    void notePeak (float p) noexcept
    {
        auto current = peak.load (std::memory_order_relaxed);
        while (p > current && ! peak.compare_exchange_weak (current, p, std::memory_order_relaxed)) {}
    }

    void noteEdit()
    {
        lastEdit = juce::Time::getMillisecondCounterHiRes();
        edited = true;
        // (from another thread: the host's timer finds it)
        if (juce::MessageManager::existsAndIsCurrentThread() && ! host.editsRest.isTimerRunning()) host.editsRest.startTimer (restMs);
    }
    /** The plug-in reports a change without saying that it is the user's. */
    void noteReport()
    {
        stateChanged = true;
        if (! juce::MessageManager::existsAndIsCurrentThread()) return;
        bool byUser = false;
        host.listeners.call ([&] (Listener& l) { byUser = byUser || l.isUserIn (uid); });
        if (byUser) noteEdit();
    }

    // Called from any thread (often the audio thread for automation inside the plug-in): there, flags only.
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index) override { held = index; }
    void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int) override { held = -1; }
    void audioProcessorParameterChanged (juce::AudioProcessor*, int index, float) override
    {
        if (held != index) return noteReport();
        stateChanged = true;
        noteEdit();
    }
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override
    {
        if (d.latencyChanged)
        {
            host.latencyDirty = true;
            host.triggerAsyncUpdate();
        }
        if (d.parameterInfoChanged || d.programChanged || d.nonParameterStateChanged)
            noteReport();
    }
};

//==============================================================================
ChainHost::ChainHost (juce::AudioProcessor& o, juce::AudioProcessorValueTreeState& s, juce::UndoManager& u)
    : owner (o), apvts (s), undo (u), numBands (s.getRawParameterValue (ids::numBands))
{
    catalog->setDefaultPreferenceFor (owner.wrapperType);
    midi.ensureSize (4096);
    takeState (apvts.state);
    apvts.state.addListener (this);
    startTimer (1000);
}

ChainHost::~ChainHost()
{
    stopTimer();
    cancelPendingUpdate();
    apvts.state.removeListener (this);

    {
        const juce::ScopedLock sl (audioLock);
        live = {};
    }
    for (auto& band : bands)
        for (auto& slot : band)
            listeners.call ([&] (Listener& l) { l.slotRemoved (slot->uid); });

    const juce::ScopedLock sl (structureLock);
    for (auto& band : bands) band.clear();
}

//==============================================================================
void ChainHost::takeState (juce::ValueTree tree)
{
    // Complete first: once the message thread has it, only the message thread changes it.
    {
        const IgnoreTreeChanges ignore (*this);
        auto chains = tree.getChildWithName (chainsType);
        const bool isNew = ! chains.isValid();
        if (isNew) chains = juce::ValueTree (chainsType);
        // At least kMaxBands BAND children (sessions saved with more bands keep their extra trees untouched).
        int count = 0;
        for (const auto& c : chains)
            if (c.hasType (bandType)) ++count;
        for (; count < kMaxBands; ++count)
            chains.appendChild (juce::ValueTree (bandType), nullptr);
        if (isNew) tree.appendChild (chains, nullptr);
    }
    const juce::ScopedLock sl (stateLock);
    state = tree;
    fullReloadPending = true;
}

juce::ValueTree ChainHost::getChainsTree() const
{
    const juce::ScopedLock sl (stateLock);
    return state.getChildWithName (chainsType);
}

juce::ValueTree ChainHost::getBandTree (int band) const
{
    int i = 0;
    for (auto c : getChainsTree())
        if (c.hasType (bandType) && i++ == band) return c;
    jassertfalse;
    return {};
}

juce::ValueTree ChainHost::findSlotTree (const juce::String& uid) const
{
    for (auto bandTree : getChainsTree())
        for (auto slot : bandTree)
            if (slot.hasType (slotType) && slot[uidProp].toString() == uid) return slot;
    return {};
}

bool ChainHost::isInChains (const juce::ValueTree& t)
{
    for (auto p = t; p.isValid(); p = p.getParent())
        if (p.hasType (chainsType)) return true;
    return false;
}

ChainHost::Slot* ChainHost::findSlot (const juce::String& uid) const
{
    for (auto& band : bands)
        for (auto& s : band)
            if (s->uid == uid) return s.get();
    return nullptr;
}

//==============================================================================
bool ChainHost::canAdd (int band) const
{
    return isBand (band) && getNumSlots (band) < kMaxSlots;
}

juce::String ChainHost::addPlugin (int band, int index, const juce::PluginDescription& desc)
{
    if (! isBand (band)) return {};
    auto bandTree = getBandTree (band);
    if (bandTree.getNumChildren() >= kMaxSlots) return {};

    juce::ValueTree slot (slotType);
    const auto uid = juce::Uuid().toString();
    slot.setProperty (uidProp, uid, nullptr);
    slot.setProperty (bypassProp, false, nullptr);
    if (auto xml = desc.createXml())
        slot.appendChild (juce::ValueTree::fromXml (*xml), nullptr);

    undo.beginNewTransaction ("Add " + desc.name);
    bandTree.addChild (slot, juce::jlimit (0, bandTree.getNumChildren(), index), &undo);
    catalog->noteUsed (desc);
    handlePendingChanges();
    return uid;
}

void ChainHost::removeSlot (const juce::String& uid)
{
    auto tree = findSlotTree (uid);
    if (! tree.isValid()) return;
    if (auto* s = findSlot (uid)) flushSlot (*s);   // so undo brings it back exactly as it was

    undo.beginNewTransaction ("Remove " + getDescription (uid).name);
    tree.getParent().removeChild (tree, &undo);
    handlePendingChanges();
}

void ChainHost::moveSlot (const juce::String& uid, int toBand, int toIndex)
{
    auto tree = findSlotTree (uid);
    if (! tree.isValid() || ! isBand (toBand)) return;
    auto from = tree.getParent();
    auto to = getBandTree (toBand);
    const int fromIndex = from.indexOf (tree);

    if (from == to)
    {
        int target = juce::jlimit (0, to.getNumChildren(), toIndex);
        if (target > fromIndex) --target;
        if (target == fromIndex) return;
        undo.beginNewTransaction ("Move " + getDescription (uid).name);
        to.moveChild (fromIndex, target, &undo);
    }
    else
    {
        if (to.getNumChildren() >= kMaxSlots) return;
        undo.beginNewTransaction ("Move " + getDescription (uid).name + " to " + getBandName (toBand, getNumBands()));
        from.removeChild (tree, &undo);
        to.addChild (tree, juce::jlimit (0, to.getNumChildren(), toIndex), &undo);
    }
    handlePendingChanges();
}

void ChainHost::replacePlugin (const juce::String& uid, const juce::PluginDescription& desc)
{
    auto tree = findSlotTree (uid);
    if (! tree.isValid()) return;
    auto parent = tree.getParent();
    const int index = parent.indexOf (tree);
    if (auto* s = findSlot (uid)) flushSlot (*s);

    juce::ValueTree slot (slotType);
    slot.setProperty (uidProp, juce::Uuid().toString(), nullptr);
    slot.setProperty (bypassProp, false, nullptr);
    if (auto xml = desc.createXml())
        slot.appendChild (juce::ValueTree::fromXml (*xml), nullptr);

    undo.beginNewTransaction ("Replace with " + desc.name);
    parent.removeChild (tree, &undo);
    parent.addChild (slot, index, &undo);
    catalog->noteUsed (desc);
    handlePendingChanges();
}

void ChainHost::setSlotBypassed (const juce::String& uid, bool b)
{
    auto tree = findSlotTree (uid);
    if (! tree.isValid() || (bool) tree[bypassProp] == b) return;
    undo.beginNewTransaction (juce::String (b ? "Bypass " : "Enable ") + getDescription (uid).name);
    tree.setProperty (bypassProp, b, &undo);
    handlePendingChanges();
}

//==============================================================================
// A split more or less. The tree holds kMaxBands bands before and after, one more in between.

void ChainHost::insertBand (int band)
{
    JUCE_ASSERT_MESSAGE_THREAD
    auto chains = getChainsTree();
    chains.addChild (juce::ValueTree (bandType), chains.indexOf (getBandTree (band)), &undo);
}

void ChainHost::finishInsertBand()
{
    // the one that was pushed out at the top: it wasn't in use
    getChainsTree().removeChild (getBandTree (kMaxBands), &undo);
    handlePendingChanges();
}

void ChainHost::prepareRemoveBand()
{
    JUCE_ASSERT_MESSAGE_THREAD
    auto chains = getChainsTree();
    chains.addChild (juce::ValueTree (bandType), chains.indexOf (getBandTree (kMaxBands - 1)) + 1, &undo);
}

void ChainHost::removeBand (int band)
{
    if (juce::isPositiveAndBelow (band, kMaxBands))
        for (auto& s : bands[(size_t) band]) flushSlot (*s);   // so undo brings them back exactly as they were
    getChainsTree().removeChild (getBandTree (band), &undo);
    handlePendingChanges();
}

void ChainHost::numBandsChanged()
{
    if (loadedBands != getNumBands()) scheduleReconcile();
    handlePendingChanges();
}

//==============================================================================
std::vector<ChainHost::SlotInfo> ChainHost::getSlots (int band) const
{
    std::vector<SlotInfo> result;
    if (! juce::isPositiveAndBelow (band, kMaxBands)) return result;
    for (auto& s : bands[(size_t) band])
    {
        SlotInfo i;
        i.uid = s->uid;
        i.name = s->desc.name;
        i.manufacturer = s->desc.manufacturerName;
        i.format = PluginCatalog::shortFormatName (s->desc);
        i.error = s->error;
        i.status = s->status;
        i.bypassed = s->bypassed;
        i.latencySamples = s->latency;
        result.push_back (i);
    }
    return result;
}

int ChainHost::getNumSlots (int band) const
{
    return juce::isPositiveAndBelow (band, kMaxBands) ? (int) bands[(size_t) band].size() : 0;
}

int ChainHost::findBand (const juce::String& uid) const
{
    for (int b = 0; b < kMaxBands; ++b)
        for (auto& s : bands[(size_t) b])
            if (s->uid == uid) return b;
    return -1;
}

juce::AudioPluginInstance* ChainHost::getInstance (const juce::String& uid) const
{
    auto* s = findSlot (uid);
    return s != nullptr && s->status == Status::ready ? s->instance.get() : nullptr;
}

float ChainHost::readSlotPeak (const juce::String& uid) noexcept
{
    auto* s = findSlot (uid);
    if (s == nullptr) return 0.0f;
    const float p = s->peak.exchange (0.0f, std::memory_order_relaxed);   // also drops what a slot left when it was switched off
    return s->bypassed || s->status != Status::ready ? 0.0f : p;
}

juce::PluginDescription ChainHost::getDescription (const juce::String& uid) const
{
    auto* s = findSlot (uid);
    return s != nullptr ? s->desc : juce::PluginDescription();
}

int ChainHost::getTotalLatency() const noexcept
{
    int l = 0;
    for (auto& b : bandLatency) l = juce::jmax (l, b.load (std::memory_order_relaxed));
    return l;
}

//==============================================================================
void ChainHost::prepare (double sr, int maxBlockSize, int channels)
{
    {
        const juce::ScopedLock al (audioLock);
        const juce::ScopedLock sl (structureLock);
        sampleRate = sr;
        blockSize = juce::jmax (1, maxBlockSize);
        numChannels = juce::jlimit (1, 2, channels);
        prepared = true;
        for (auto& band : bands)
            for (auto& s : band)
                if (s->instance != nullptr) prepareInstance (*s);
    }
    publish();
}

void ChainHost::release()
{
    const juce::ScopedLock al (audioLock);
    const juce::ScopedLock sl (structureLock);
    for (auto& band : bands)
        for (auto& s : band)
            if (s->instance != nullptr && s->instancePrepared)
            {
                s->instance->releaseResources();
                s->instancePrepared = false;
            }
    prepared = false;
}

void ChainHost::setNonRealtime (bool b) noexcept
{
    nonRealtime = b;
    const juce::ScopedLock sl (structureLock);
    for (auto& band : bands)
        for (auto& s : band)
            if (s->instance != nullptr) s->instance->setNonRealtime (b);
}

void ChainHost::prepareInstance (Slot& s)
{
    auto& inst = *s.instance;
    if (s.instancePrepared) inst.releaseResources();

    // Main bus = our channel layout; side-chains and extra buses off.
    const auto set = numChannels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
    auto layout = inst.getBusesLayout();
    for (int i = 0; i < layout.inputBuses.size(); ++i)
        layout.inputBuses.getReference (i) = i == 0 ? set : juce::AudioChannelSet::disabled();
    for (int i = 0; i < layout.outputBuses.size(); ++i)
        layout.outputBuses.getReference (i) = i == 0 ? set : juce::AudioChannelSet::disabled();
    if (! inst.setBusesLayout (layout))
    {
        auto mainOnly = inst.getBusesLayout();
        if (! mainOnly.inputBuses.isEmpty())  mainOnly.inputBuses.getReference (0) = set;
        if (! mainOnly.outputBuses.isEmpty()) mainOnly.outputBuses.getReference (0) = set;
        if (! inst.setBusesLayout (mainOnly) && numChannels == 2)
        {
            // Mono-only plug-in: run it on the mono sum.
            auto mono = inst.getBusesLayout();
            if (! mono.inputBuses.isEmpty())  mono.inputBuses.getReference (0) = juce::AudioChannelSet::mono();
            if (! mono.outputBuses.isEmpty()) mono.outputBuses.getReference (0) = juce::AudioChannelSet::mono();
            inst.setBusesLayout (mono);
        }
    }

    inst.setRateAndBufferSizeDetails (sampleRate, blockSize);
    inst.prepareToPlay (sampleRate, blockSize);
    inst.setNonRealtime (nonRealtime.load());
    s.instancePrepared = true;

    s.inChannels = inst.getMainBusNumInputChannels();
    s.outChannels = inst.getMainBusNumOutputChannels();
    const int scratchChannels = juce::jmax (1, numChannels, inst.getTotalNumInputChannels(), inst.getTotalNumOutputChannels());
    s.scratch.setSize (scratchChannels, blockSize, false, true, false);
    s.latency = inst.getLatencySamples();
}

//==============================================================================
void ChainHost::applySavedState (Slot& s, const juce::ValueTree& slotTree)
{
    const auto encoded = slotTree[stateProp].toString();
    if (s.instance == nullptr || encoded.isEmpty()) return;
    juce::MemoryBlock mb;
    if (mb.fromBase64Encoding (encoded) && mb.getSize() > 0)
        s.instance->setStateInformation (mb.getData(), (int) mb.getSize());
}

void ChainHost::flushSlot (Slot& s)
{
    if (s.instance == nullptr || s.status != Status::ready) return;
    auto tree = findSlotTree (s.uid);
    if (! tree.isValid()) return;
    if (fullReloadPending) return;   // the tree was just restored and is ahead of the plug-ins: they still have to take their state from it
    juce::MemoryBlock mb;
    s.instance->getStateInformation (mb);
    s.stateChanged = false;
    const IgnoreTreeChanges ignore (*this);
    const auto write = [&] { tree.setProperty (stateProp, mb.toBase64Encoding(), nullptr); };
    // Quietly unless the user has changed something: this is also written after a restore and while the host saves, and it must not
    // ask to save again for that.
    if (s.edited.exchange (false)) write();
    else st::ProcessorBase::changeQuietly (apvts, write);
}

void ChainHost::flushStates (bool onlyChanged)
{
    JUCE_ASSERT_MESSAGE_THREAD
    for (auto& band : bands)
        for (auto& s : band)
            if (! onlyChanged || (s->stateChanged.load() && ! s->edited.load()))   // (edits have a time of their own)
                flushSlot (*s);
}

/** Writes the states of the plug-ins the user has changed something in, each when that has come to rest. */
void ChainHost::flushEdits()
{
    JUCE_ASSERT_MESSAGE_THREAD
    const double now = juce::Time::getMillisecondCounterHiRes();
    double next = 0.0;
    for (auto& band : bands)
        for (auto& s : band)
        {
            if (! s->edited.load()) continue;
            const double left = s->lastEdit.load() + Slot::restMs - now;
            if (left <= 0.0) flushSlot (*s);
            else next = next > 0.0 ? juce::jmin (next, left) : left;
        }
    if (next > 0.0) editsRest.startTimer (juce::jmax (1, juce::roundToInt (next)));
    else editsRest.stopTimer();
}

//==============================================================================
void ChainHost::scheduleReconcile()
{
    reconcilePending = true;
    triggerAsyncUpdate();
}

void ChainHost::valueTreePropertyChanged (juce::ValueTree& t, const juce::Identifier& prop)
{
    if (ignoringTreeChanges == 0 && t.hasType (slotType) && prop == bypassProp)
        scheduleReconcile();
}

void ChainHost::valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree& child)
{
    if (ignoringTreeChanges > 0) return;
    if (parent.hasType (chainsType) && child.hasType (bandType)) holdSettings();
    if (child.hasType (chainsType) || isInChains (parent)) scheduleReconcile();
}

void ChainHost::valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree& child, int)
{
    if (ignoringTreeChanges > 0) return;
    if (parent.hasType (chainsType) && child.hasType (bandType)) holdSettings();
    if (child.hasType (chainsType) || isInChains (parent)) scheduleReconcile();
}

/** The bands' parameters are about to change with their chains: the audio thread waits for the reconcile that follows. */
void ChainHost::holdSettings()
{
    const juce::ScopedLock al (audioLock);
    bandsMoving = true;
}

void ChainHost::valueTreeChildOrderChanged (juce::ValueTree& parent, int, int)
{
    if (ignoringTreeChanges == 0 && isInChains (parent))
        scheduleReconcile();
}

void ChainHost::valueTreeRedirected (juce::ValueTree& tree)
{
    // Preset, A/B or session: may arrive on a host thread, so only take it and flag it. (The apvts listens to its state from the
    // start, so it has added missing parameters by now.)
    takeState (tree);
    scheduleReconcile();
}

void ChainHost::handleAsyncUpdate()
{
    if (reconcilePending.exchange (false))
        reconcile (fullReloadPending.exchange (false));

    if (latencyDirty.exchange (false))
    {
        publish();
        notifyChanged();
    }
}

//==============================================================================
void ChainHost::reconcile (bool fullReload)
{
    JUCE_ASSERT_MESSAGE_THREAD
    auto chains = getChainsTree();

    std::map<juce::String, std::unique_ptr<Slot>> pool;
    {
        const juce::ScopedLock sl (structureLock);
        for (auto& band : bands)
        {
            for (auto& s : band)
            {
                auto uid = s->uid;
                pool[uid] = std::move (s);
            }
            band.clear();
        }
    }

    const int inUse = loadedBands = getNumBands();
    std::array<std::vector<std::unique_ptr<Slot>>, kMaxBands> next;
    std::vector<std::pair<Slot*, juce::ValueTree>> toLoad;

    int b = 0;
    for (auto bandTree : chains)
    {
        if (! bandTree.hasType (bandType)) continue;
        if (b >= inUse) break;

        for (auto slotTree : bandTree)
        {
            if (! slotTree.hasType (slotType) || (int) next[(size_t) b].size() >= kMaxSlots) continue;

            auto uid = slotTree[uidProp].toString();
            if (uid.isEmpty())
            {
                uid = juce::Uuid().toString();
                const IgnoreTreeChanges ignore (*this);
                st::ProcessorBase::changeQuietly (apvts, [&] { slotTree.setProperty (uidProp, uid, nullptr); });
            }

            juce::PluginDescription desc;
            if (auto xml = slotTree.getChildWithName (pluginType).createXml())
                desc.loadFromXml (*xml);

            std::unique_ptr<Slot> slot;
            auto it = pool.find (uid);
            if (it != pool.end() && it->second->desc.createIdentifierString() == desc.createIdentifierString())
            {
                slot = std::move (it->second);
                pool.erase (it);
                if (fullReload)
                {
                    if (slot->status == Status::ready)
                    {
                        applySavedState (*slot, slotTree);
                        slot->edited = false;   // what was changed before is gone, and what it has just reported is no edit
                    }
                    else if (slot->status == Status::failed) toLoad.emplace_back (slot.get(), slotTree);
                }
            }
            else
            {
                slot = std::make_unique<Slot> (*this);
                slot->uid = uid;
                slot->desc = desc;
                toLoad.emplace_back (slot.get(), slotTree);
            }

            const bool wasBypassed = std::exchange (slot->bypassed, (bool) slotTree[bypassProp]);
            if (wasBypassed) slot->peak.store (0.0f, std::memory_order_relaxed);   // not from before it was switched off
            next[(size_t) b].push_back (std::move (slot));
        }
        ++b;
    }

    {
        const juce::ScopedLock sl (structureLock);
        bands = std::move (next);
    }

    // Those whose band is just not in use any more keep their latest settings.
    if (! fullReload)
        for (auto& entry : pool) flushSlot (*entry.second);

    // Leftovers are gone from the tree: close their editors, swap them out of the audio snapshot, then destroy.
    for (auto& entry : pool)   // (not a structured binding: clang 15, the Linux build, can't capture one)
        listeners.call ([&entry] (Listener& l) { l.slotRemoved (entry.first); });
    publish (true);
    pool.clear();

    for (auto& [slot, tree] : toLoad)
        startLoad (*slot, tree);

    notifyChanged();
}

void ChainHost::startLoad (Slot& s, const juce::ValueTree& slotTree)
{
    s.status = Status::loading;
    s.error = {};
    const int generation = ++s.loadGeneration;
    const auto uid = s.uid;

    auto& formats = catalog->getFormatManager();
    juce::AudioPluginFormat* format = nullptr;
    for (auto* f : formats.getFormats())
        if (f->getName() == s.desc.pluginFormatName) format = f;

    if (format == nullptr || s.desc.fileOrIdentifier.isEmpty())
    {
        finishLoad (uid, generation, nullptr, s.desc.pluginFormatName.isEmpty() ? "Unknown plug-in" : s.desc.pluginFormatName + " is not supported");
        return;
    }

    if (! formats.doesPluginStillExist (s.desc))
    {
        finishLoad (uid, generation, nullptr, "Not installed");
        return;
    }

    juce::ignoreUnused (slotTree);

    if (! format->requiresUnblockedMessageThreadDuringCreation (s.desc))
    {
        // AUv2 / VST3: synchronous, so a restored session is complete before playback starts.
        juce::String error;
        auto instance = formats.createPluginInstance (s.desc, sampleRate, blockSize, error);
        finishLoad (uid, generation, std::move (instance), error);
        return;
    }

    // AUv3: must be created asynchronously.
    formats.createPluginInstanceAsync (s.desc, sampleRate, blockSize,
        [weak = juce::WeakReference<ChainHost> (this), uid, generation] (std::unique_ptr<juce::AudioPluginInstance> instance, const juce::String& error)
        {
            if (auto* self = weak.get())
                self->finishLoad (uid, generation, std::move (instance), error);
            else
                closePlugin (std::move (instance));
        });
}

void ChainHost::finishLoad (const juce::String& uid, int generation, std::unique_ptr<juce::AudioPluginInstance> instance,
                            const juce::String& error)
{
    auto* s = findSlot (uid);
    if (s == nullptr || s->loadGeneration != generation)
    {
        closePlugin (std::move (instance));   // removed or reloaded meanwhile
        return;
    }

    if (instance == nullptr)
    {
        s->status = Status::failed;
        s->error = error.isNotEmpty() ? error : juce::String ("Couldn't load");
        notifyChanged();
        return;
    }

    {
        const juce::ScopedLock sl (structureLock);
        s->instance = std::move (instance);
        s->instancePrepared = false;
        prepareInstance (*s);
    }
    applySavedState (*s, findSlotTree (uid));
    s->latency = s->instance->getLatencySamples();
    s->instance->addListener (s);
    s->status = Status::ready;

    publish();
    notifyChanged();
}

//==============================================================================
void ChainHost::publish (bool bandsInPlace)
{
    Live next;
    double tail = 0.0;
    {
        const juce::ScopedLock sl (structureLock);
        for (int b = 0; b < kMaxBands; ++b)
        {
            double bandTail = 0.0;
            for (auto& s : bands[(size_t) b])
            {
                if (s->status != Status::ready || s->instance == nullptr) continue;
                s->latency = s->instance->getLatencySamples();
                if (s->bypassed || next.count[(size_t) b] >= kMaxSlots) continue;
                next.slots[(size_t) b][(size_t) next.count[(size_t) b]++] = s.get();
                next.latency[(size_t) b] += juce::jmax (0, s->latency);
                bandTail += juce::jmax (0.0, s->instance->getTailLengthSeconds());
            }
            tail = juce::jmax (tail, bandTail);
        }
    }

    {
        const juce::ScopedLock al (audioLock);
        live = next;
        if (bandsInPlace) bandsMoving = false;
        for (int b = 0; b < kMaxBands; ++b)
            bandLatency[(size_t) b].store (next.latency[(size_t) b], std::memory_order_relaxed);
    }
    tailSeconds = tail;

    const int total = getTotalLatency();
    if (total != lastTotalLatency)
    {
        lastTotalLatency = total;
        if (onLatencyChanged) onLatencyChanged();
    }
}

void ChainHost::notifyChanged()
{
    listeners.call ([] (Listener& l) { l.chainsChanged(); });
}

//==============================================================================
ChainHost::AudioScope::AudioScope (ChainHost& h, juce::AudioPlayHead* ph) noexcept
    : host (h), playHead (ph), locked (h.audioLock.tryEnter())
{
}

ChainHost::AudioScope::~AudioScope()
{
    if (locked) host.audioLock.exit();
}

int ChainHost::AudioScope::getBandLatency (int band) const noexcept
{
    return locked ? host.live.latency[(size_t) band] : host.bandLatency[(size_t) band].load (std::memory_order_relaxed);
}

bool ChainHost::AudioScope::processBand (int band, juce::AudioBuffer<float>& buffer, int n) noexcept
{
    if (! locked) return false;
    const auto& snapshot = host.live;
    for (int i = 0; i < snapshot.count[(size_t) band]; ++i)
        processSlot (*snapshot.slots[(size_t) band][(size_t) i], buffer, n, host.midi, playHead);
    return true;
}

void ChainHost::processSlot (Slot& s, juce::AudioBuffer<float>& band, int n, juce::MidiBuffer& midi, juce::AudioPlayHead* playHead) noexcept
{
    auto& inst = *s.instance;
    const int bandCh = band.getNumChannels();
    const int scratchCh = s.scratch.getNumChannels();
    n = juce::jmin (n, s.scratch.getNumSamples());

    if (s.inChannels == 1 && bandCh > 1)
    {
        s.scratch.copyFrom (0, 0, band.getReadPointer (0), n, 0.5f);
        s.scratch.addFrom (0, 0, band.getReadPointer (1), n, 0.5f);
        for (int c = 1; c < scratchCh; ++c) s.scratch.clear (c, 0, n);
    }
    else
    {
        for (int c = 0; c < scratchCh; ++c)
        {
            if (c < bandCh) s.scratch.copyFrom (c, 0, band, c, 0, n);
            else            s.scratch.clear (c, 0, n);
        }
    }

    juce::AudioBuffer<float> view (s.scratch.getArrayOfWritePointers(), scratchCh, n);
    midi.clear();
    inst.setPlayHead (playHead);
    inst.processBlock (view, midi);

    if (s.outChannels == 1 && bandCh > 1)
    {
        for (int c = 0; c < bandCh; ++c) band.copyFrom (c, 0, view, 0, 0, n);
    }
    else
    {
        for (int c = 0; c < juce::jmin (bandCh, juce::jmax (1, s.outChannels), scratchCh); ++c)
            band.copyFrom (c, 0, view, c, 0, n);
    }

    s.notePeak (band.getMagnitude (0, n));
}

} // namespace stsplit
