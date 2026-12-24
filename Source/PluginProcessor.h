#pragma once
#include "Params.h"
#include "dsp/Engine.h"
#include "host/ChainHost.h"

class StSplitProcessor : public st::ProcessorBase, private juce::AsyncUpdater, private juce::AudioProcessorValueTreeState::Listener
{
public:
    StSplitProcessor();
    ~StSplitProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;
    void setNonRealtime (bool) noexcept override;

    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    std::unique_ptr<juce::Component> createStripView() override;
    int getStripWidth (int height) const override { return st::CardView::widthFor (height, 1.2f, 4); }
    st::InstanceRegistry::Card getCard() const override;
    juce::RangedAudioParameter* getCardBypass() const override { return apvts.getParameter (stsplit::ids::bypass); }
    double getTailLengthSeconds() const override { return chains.getTailSeconds(); }

    void getStateInformation (juce::MemoryBlock&) override;

    //==============================================================================
    stsplit::ChainHost& getChains() noexcept { return chains; }
    stsplit::Engine& getEngine() noexcept { return engine; }
    juce::RangedAudioParameter& bandParam (int band, const juce::String& suffix) { return param (stsplit::ids::band (band, suffix)); }
    /** What the hosted plug-ins change, for the "Changes" analyser: the summed bands (mono) just before and just after
        their chains. "After" is dry + mix * (chain output - dry) with mix = band Mix * global Mix. Input gain is in both;
        band Level, mute / solo and output gain are in neither, so a muted or un-soloed band still shows what its plug-ins
        do. The two are latency-aligned with each other, and identical sample for sample where nothing is changed.

        Off at first (AnalyzerSource::setActive (false)), unlike preAnalyzer / postAnalyzer: the taps run only while at
        least one of them is active. Hold a ChangesTap while you show them. Nothing is written while off, so start with cleared displays.

        To compare them sample by sample use the history taps, not the FIFOs (a FIFO drops samples on its own when it is
        full): every block goes to chainInAnalyzer first, so with w = chainOutAnalyzer.getHistoryPosition(),
        readFrom (w - n, ..., n) gives the same n samples from both. */
    st::AnalyzerSource chainInAnalyzer, chainOutAnalyzer;
    /** Whoever shows the taps (the window, a card in a multiview) holds one of these while it does; they run while there is one. */
    class ChangesTap
    {
    public:
        explicit ChangesTap (StSplitProcessor& p) : proc (p) { proc.countTaps (1); }
        ~ChangesTap() { proc.countTaps (-1); }
    private:
        StSplitProcessor& proc;
        JUCE_DECLARE_NON_COPYABLE (ChangesTap)
    };

    //==============================================================================
    // The splits and bands in use. Bands count from the bottom; split i lies between band i and band i + 1.
    int getNumBands() const noexcept   { return juce::jlimit (stsplit::kMinBands, stsplit::kMaxBands, numBands.getInt()); }
    int getNumSplits() const noexcept  { return getNumBands() - 1; }
    /** Where split `i` is. Always above the one below it, also if a host sets their parameters in another order. */
    float getCrossover (int i) const noexcept;

    /** Moves split point `index`, keeping a little distance to its neighbours (message thread). */
    void setCrossover (int index, float hz, bool asGesture);
    /** Where split point `index` can go. */
    juce::Range<float> getCrossoverRange (int index) const noexcept;

    /** "below 400 Hz", "400 Hz - 2.5 kHz", "above 2.5 kHz". */
    juce::String getBandRangeText (int band) const;
    /** The band that a frequency lies in. */
    int getBandAt (float hz) const noexcept;
    /** Where a further split fits into `band`: empty if there are kMaxBands bands or the band is too narrow. */
    juce::Range<float> getNewSplitRange (int band) const noexcept;
    /** Divides the band at `hz` (moved into getNewSplitRange if it is too close to a neighbour). The part below keeps the
        band's plug-ins; the new band above starts without any, with the same settings, so nothing gets louder or quieter.
        One undo step. Returns the new band, or -1 if there is no room. Message thread. */
    int addSplit (float hz);
    /** Joins the two bands at `split` into one: `keepBand` (one of the two) stays with its plug-ins and settings and takes over
        the range of the other, which goes with its plug-ins. One undo step. Message thread. */
    void removeSplit (int split, int keepBand);

private:
    stsplit::Engine engine;
    stsplit::ChainHost chains;
    bool prepared = false;

    st::params::Ref inGain, outGain, mix, slope, numBands, bypassAll;
    juce::CriticalSection tapLock;
    int numTaps = 0;
    void countTaps (int change);
    std::array<st::params::Ref, stsplit::kMaxCrossovers> crossovers;
    struct BandRefs { st::params::Ref level, mix, mute, solo, bypass; };
    std::array<BandRefs, stsplit::kMaxBands> bandRefs;

    void updateEngineSettings() noexcept;
    void handleAsyncUpdate() override;   // latency and the bands' names → host
    void parameterChanged (const juce::String&, float) override { triggerAsyncUpdate(); }   // the number of bands
    void bandsChanged();
    juce::Array<float> getCrossovers() const;
    void setPlain (const juce::String& id, float plain);
    void copyBandSettings (int from, int to);
    int announcedBands = stsplit::kMinBands;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StSplitProcessor)
};
