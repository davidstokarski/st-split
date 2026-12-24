#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ui/Style.h"
#include "ui/Strip.h"

using namespace stsplit;

namespace
{
    constexpr double kMaxLatencySeconds = 2.0;   // longest chain latency the band alignment can absorb
    constexpr float kMinRatio = 1.18f;           // between neighbouring splits (about a quarter of an octave)
    constexpr float kLowestSplit = 20.0f, kHighestSplit = 20000.0f;
    constexpr float kLowestNewSplit = 25.0f, kHighestNewSplit = 18000.0f;   // a new band has something in it
}

StSplitProcessor::StSplitProcessor()
    : ProcessorBase (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                      .withOutput ("Output", juce::AudioChannelSet::stereo(), true),
                     createParameterLayout()),
      chains (*this, apvts, undoManager)
{
    stsplit::style::applyTheme();   // ST family look, ST Split colours (ui/Style.cpp)

    chainInAnalyzer.setActive (false);
    chainOutAnalyzer.setActive (false);

    // A new instance starts with the "Changes" analyser. Restoring a session replaces this with what it holds; an older
    // one without a mode then shows what it always did ("Post", see StSplitEditor::followStoredAnalyzerMode).
    uiState.setProperty ("analyzer", (int) SplitDisplay::AnalyzerMode::changes, nullptr);

    inGain.bind (apvts, ids::inputGain);
    outGain.bind (apvts, ids::outputGain);
    mix.bind (apvts, ids::mix);
    slope.bind (apvts, ids::slope);
    numBands.bind (apvts, ids::numBands);
    bypassAll.bind (apvts, ids::bypass);
    presets.keepParameters = { ids::bypass };
    ab.keepParameters = { ids::bypass };
    apvts.addParameterListener (ids::numBands, this);
    for (int i = 0; i < kMaxCrossovers; ++i)
        crossovers[(size_t) i].bind (apvts, ids::crossover (i));
    for (int b = 0; b < kMaxBands; ++b)
    {
        auto& r = bandRefs[(size_t) b];
        r.level.bind (apvts, ids::band (b, "level"));
        r.mix.bind (apvts, ids::band (b, "mix"));
        r.mute.bind (apvts, ids::band (b, "mute"));
        r.solo.bind (apvts, ids::band (b, "solo"));
        r.bypass.bind (apvts, ids::band (b, "bypass"));
    }

    // Presets hold the whole chain (plug-ins and their settings); the factory ones are empty starting points.
    presets.addFactoryPreset ("Init", "Templates", {});
    presets.addFactoryPreset ("Sub Split 120 Hz", "Templates", { { ids::crossover (0), 120.0f }, { ids::slope, 2.0f } });
    presets.addFactoryPreset ("Low End 250 Hz", "Templates", { { ids::crossover (0), 250.0f } });
    presets.addFactoryPreset ("Vocal Body 1.2 kHz", "Templates", { { ids::crossover (0), 1200.0f } });
    presets.addFactoryPreset ("Air 6 kHz", "Templates", { { ids::crossover (0), 6000.0f }, { ids::slope, 0.0f } });

    chains.onLatencyChanged = [this]
    {
        if (juce::MessageManager::existsAndIsCurrentThread()) handleAsyncUpdate();
        else triggerAsyncUpdate();
    };
}

StSplitProcessor::~StSplitProcessor()
{
    unregisterInstance();   // first: views of this instance (elsewhere) still use its members
    apvts.removeParameterListener (ids::numBands, this);
    cancelPendingUpdate();
}

//==============================================================================
void StSplitProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    prepareShell (sampleRate);
    chainInAnalyzer.prepare (sampleRate);
    chainOutAnalyzer.prepare (sampleRate);

    const int channels = juce::jmax (1, getTotalNumOutputChannels());
    const int block = juce::jmax (1, samplesPerBlock);
    engine.prepare (sampleRate, block, channels, (int) std::ceil (sampleRate * kMaxLatencySeconds));
    chains.prepare (sampleRate, block, channels);
    updateEngineSettings();
    engine.reset();
    prepared = true;

    setLatencySamples (juce::jmin (chains.getTotalLatency(), engine.getMaxLatencySamples()));
}

void StSplitProcessor::releaseResources()
{
    chains.release();
    prepared = false;
}

void StSplitProcessor::setNonRealtime (bool b) noexcept
{
    AudioProcessor::setNonRealtime (b);
    chains.setNonRealtime (b);
}

void StSplitProcessor::handleAsyncUpdate()
{
    if (announcedBands != getNumBands()) bandsChanged();
    setLatencySamples (juce::jmin (chains.getTotalLatency(), engine.getMaxLatencySamples()));
}

/** Whoever changed the number of bands: the chains in use, and the names the host shows for the bands' parameters. */
void StSplitProcessor::bandsChanged()
{
    announcedBands = getNumBands();
    chains.numBandsChanged();
    updateHostDisplay (ChangeDetails().withParameterInfoChanged (true));
}

void StSplitProcessor::updateEngineSettings() noexcept
{
    EngineSettings s;
    s.numBands = getNumBands();
    s.slope = (st::dsp::Crossover::Slope) juce::jlimit (0, 2, slope.getInt());
    for (int i = 0; i < s.numBands - 1; ++i)
        s.crossovers[(size_t) i] = getCrossover (i);
    s.inputGainDb = inGain.get();
    s.outputGainDb = outGain.get();
    s.mix = mix.get() * 0.01f;

    bool anySolo = false;
    for (int b = 0; b < s.numBands; ++b) anySolo |= bandRefs[(size_t) b].solo.getBool();

    for (int b = 0; b < s.numBands; ++b)
    {
        const auto& r = bandRefs[(size_t) b];
        auto& band = s.bands[(size_t) b];
        band.levelDb = r.level.get();
        band.mix = r.mix.get() * 0.01f;
        band.bypass = r.bypass.getBool();
        band.audible = ! (r.mute.getBool() || (anySolo && ! r.solo.getBool()));
    }
    if (bypassAll.getBool())   // the bands as they came in, only as late as the plug-ins are: these keep running, so switching doesn't click
    {
        s.inputGainDb = s.outputGainDb = s.mix = 0.0f;
        for (auto& band : s.bands) band.audible = true;
    }
    engine.setSettings (s);
}

void StSplitProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    midiMessages.clear();

    const int numIn = getTotalNumInputChannels();
    const int numOut = getTotalNumOutputChannels();
    const int total = buffer.getNumSamples();
    for (int c = numIn; c < numOut; ++c)
        buffer.clear (c, 0, total);
    if (! prepared) return;

    // a sample that is not a number would stay in the crossover's filters for good: such samples become silence
    for (int c = 0; c < juce::jmin (numIn, buffer.getNumChannels()); ++c)
    {
        float* p = buffer.getWritePointer (c);
        float test = 0.0f;
        for (int i = 0; i < total; ++i) test += p[i] * 0.0f;   // stays 0 unless a sample is infinite or not a number
        if (std::isnan (test))
            for (int i = 0; i < total; ++i)
                if (! std::isfinite (p[i])) p[i] = 0.0f;
    }

    inputMeter.push (buffer, total);
    preAnalyzer.push (buffer, total);

    const int channels = juce::jmin (2, numOut);
    const int maxBlock = engine.getMaxBlockSize();
    const bool tapChains = chainInAnalyzer.isActive() || chainOutAnalyzer.isActive();

    // One scope per host block: the chain snapshot can't change underneath us.
    ChainHost::AudioScope scope (chains, getPlayHead());
    if (scope.canTakeSettings()) updateEngineSettings();
    for (int start = 0; start < total; start += maxBlock)
    {
        const int n = juce::jmin (maxBlock, total - start);
        float* ptrs[2] = { buffer.getWritePointer (0, start), channels > 1 ? buffer.getWritePointer (1, start) : nullptr };
        juce::AudioBuffer<float> chunk (ptrs, channels, n);
        engine.process (chunk, n, &scope, tapChains);
        if (tapChains)
        {
            const float* in = engine.getChainInTap();
            const float* out = engine.getChainOutTap();
            chainInAnalyzer.push (&in, 1, n);   // "in" first: see the header
            chainOutAnalyzer.push (&out, 1, n);
        }
    }

    outputMeter.push (buffer, total);
    postAnalyzer.push (buffer, total);
}

//==============================================================================
void StSplitProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    // The hosted plug-ins' current settings go into the tree first (only safe on the message thread; elsewhere the
    // tree holds what was flushed within the last second).
    if (juce::MessageManager::existsAndIsCurrentThread())
        chains.flushStates();
    ProcessorBase::getStateInformation (dest);
}

//==============================================================================
float StSplitProcessor::getCrossover (int index) const noexcept
{
    float hz = crossovers[0].get();
    for (int i = 1; i <= index; ++i)
        hz = juce::jmax (crossovers[(size_t) i].get(), hz * st::dsp::Crossover::kMinNeighbourRatio);
    return hz;
}

juce::Array<float> StSplitProcessor::getCrossovers() const
{
    juce::Array<float> hzs;
    for (int i = 0; i < getNumSplits(); ++i) hzs.add (getCrossover (i));
    return hzs;
}

juce::Range<float> StSplitProcessor::getCrossoverRange (int index) const noexcept
{
    const float lo = index > 0 ? getCrossover (index - 1) * kMinRatio : kLowestSplit;
    const float hi = index < getNumSplits() - 1 ? getCrossover (index + 1) / kMinRatio : kHighestSplit;
    return { lo, juce::jmax (lo, hi) };
}

void StSplitProcessor::setCrossover (int index, float hz, bool asGesture)
{
    if (! juce::isPositiveAndBelow (index, getNumSplits())) return;
    hz = getCrossoverRange (index).clipValue (hz);

    auto& p = param (ids::crossover (index));
    if (asGesture) p.beginChangeGesture();
    p.setValueNotifyingHost (p.convertTo0to1 (hz));
    if (asGesture) p.endChangeGesture();
}

juce::String StSplitProcessor::getBandRangeText (int band) const
{
    using st::params::formatHz;
    if (band <= 0) return "below " + formatHz (getCrossover (0));
    if (band >= getNumBands() - 1) return "above " + formatHz (getCrossover (getNumSplits() - 1));
    return formatHz (getCrossover (band - 1)) + " - " + formatHz (getCrossover (band));
}

int StSplitProcessor::getBandAt (float hz) const noexcept
{
    int band = 0;
    while (band < getNumSplits() && hz >= getCrossover (band)) ++band;
    return band;
}

juce::Range<float> StSplitProcessor::getNewSplitRange (int band) const noexcept
{
    const int n = getNumBands();
    if (n >= kMaxBands || ! juce::isPositiveAndBelow (band, n)) return {};
    const float lo = band > 0 ? juce::jmax (kLowestNewSplit, getCrossover (band - 1) * kMinRatio) : kLowestNewSplit;
    const float hi = band < n - 1 ? juce::jmin (kHighestNewSplit, getCrossover (band) / kMinRatio) : kHighestNewSplit;
    return lo < hi ? juce::Range<float> (lo, hi) : juce::Range<float>();
}

void StSplitProcessor::setPlain (const juce::String& id, float plain)
{
    auto& p = param (id);
    p.beginChangeGesture();
    p.setValueNotifyingHost (p.convertTo0to1 (plain));
    p.endChangeGesture();
}

void StSplitProcessor::copyBandSettings (int from, int to)
{
    for (auto& suffix : ids::bandSuffixes)
    {
        auto& p = bandParam (to, suffix);
        p.beginChangeGesture();
        p.setValueNotifyingHost (bandParam (from, suffix).getValue());
        p.endChangeGesture();
    }
}

int StSplitProcessor::addSplit (float hz)
{
    const int n = getNumBands(), band = getBandAt (hz), added = band + 1;
    const auto range = getNewSplitRange (band);
    if (range.isEmpty()) return -1;

    undoManager.takeValues();   // what changed until now belongs to the step before
    undoManager.beginNewTransaction ("Add split");
    chains.insertBand (added);

    auto hzs = getCrossovers();
    hzs.insert (band, range.clipValue (hz));
    for (int b = n; b > band; --b) copyBandSettings (b - 1, b);
    for (int i = band; i < hzs.size(); ++i) setPlain (ids::crossover (i), hzs[i]);
    setPlain (ids::numBands, (float) (n + 1));

    undoManager.takeValues();
    chains.finishInsertBand();
    handleUpdateNowIfNeeded();
    return added;
}

void StSplitProcessor::removeSplit (int split, int keepBand)
{
    const int n = getNumBands();
    if (n <= kMinBands || ! juce::isPositiveAndBelow (split, n - 1) || (keepBand != split && keepBand != split + 1)) return;
    const int gone = keepBand == split ? split + 1 : split;

    undoManager.takeValues();
    undoManager.beginNewTransaction ("Remove split");
    chains.prepareRemoveBand();

    auto hzs = getCrossovers();
    hzs.remove (split);
    for (int b = gone; b < n - 1; ++b) copyBandSettings (b + 1, b);
    for (int i = split; i < hzs.size(); ++i) setPlain (ids::crossover (i), hzs[i]);
    setPlain (ids::numBands, (float) (n - 1));

    // what is no longer in use is at its defaults, as in a new instance
    for (auto& suffix : ids::bandSuffixes)
        if (auto& p = bandParam (n - 1, suffix); ! juce::exactlyEqual (p.getValue(), p.getDefaultValue()))
            setPlain (ids::band (n - 1, suffix), p.convertFrom0to1 (p.getDefaultValue()));
    setPlain (ids::crossover (n - 2), defaults::crossovers[n - 2]);

    undoManager.takeValues();
    chains.removeBand (gone);
    handleUpdateNowIfNeeded();
}

void StSplitProcessor::countTaps (int change)
{
    const juce::ScopedLock lock (tapLock);
    numTaps += change;
    chainInAnalyzer.setActive (numTaps > 0);
    chainOutAnalyzer.setActive (numTaps > 0);
}

std::unique_ptr<juce::Component> StSplitProcessor::createStripView() { return std::make_unique<SplitStrip> (*this); }

st::InstanceRegistry::Card StSplitProcessor::getCard() const
{
    juce::StringArray words { "bands crossover" };
    for (int b = 0; b < getNumBands(); ++b)
        for (auto& slot : chains.getSlots (b)) words.addIfNotAlreadyThere (slot.name);
    return { "Split", "M2.1 7.2A4.9 4.9 0 1 0 11.9 7.2A4.9 4.9 0 1 0 2.1 7.2ZM6.1 10.8A4.9 4.9 0 1 0 15.9 10.8A4.9 4.9 0 1 0 6.1 10.8Z", words.joinIntoString (" ") };
}

juce::AudioProcessorEditor* StSplitProcessor::createEditor()
{
    return new StSplitEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new StSplitProcessor();
}
