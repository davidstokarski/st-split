// The "Changes" analyser's taps (what goes into and what comes out of the hosted chains) and the slots' level meters.
// Hosts little in-process plug-ins of its own (a gain with a latency), so every expected sample is known.
#include "PluginProcessor.h"
#include <st_shell/testing/st_test_app.h>
#include <cstdlib>
#include <new>
#include <thread>
#if JUCE_MAC
 #include <dlfcn.h>
#endif

using namespace stsplit;

int runTapTests();

//==============================================================================
// Allocations on the thread that armed the counter: operator new everywhere, plus malloc itself on macOS.
static thread_local bool countAllocations = false;
static thread_local int numAllocations = 0;

static void* countedAlloc (std::size_t n)
{
    if (countAllocations) ++numAllocations;
    if (auto* p = std::malloc (n == 0 ? 1 : n)) return p;
    throw std::bad_alloc();
}
void* operator new (std::size_t n)                       { return countedAlloc (n); }
void* operator new[] (std::size_t n)                     { return countedAlloc (n); }
void operator delete (void* p) noexcept                  { std::free (p); }
void operator delete[] (void* p) noexcept                { std::free (p); }
void operator delete (void* p, std::size_t) noexcept     { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept   { std::free (p); }

namespace
{
int failures = 0;
void check (bool ok, const juce::String& what)
{
    std::cout << (ok ? "  ok   " : "  FAIL ") << what << "\n";
    if (! ok) ++failures;
}

#if JUCE_MAC
// libmalloc calls this hook (what `malloc_history` uses) for every malloc / realloc / free. Looked up by name: it isn't in a header.
using MallocLogger = void (uint32_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uint32_t);
void logMalloc (uint32_t type, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uint32_t)
{
    if (countAllocations && (type & 2) != 0) ++numAllocations;   // 2: allocation
}
#endif

/** Counts every allocation made by `fn` on this thread. */
template <typename Fn> int allocationsIn (Fn&& fn)
{
   #if JUCE_MAC
    static auto* hook = reinterpret_cast<MallocLogger**> (dlsym (RTLD_DEFAULT, "malloc_logger"));
    if (hook != nullptr) *hook = &logMalloc;
   #endif
    numAllocations = 0;
    countAllocations = true;
    fn();
    countAllocations = false;
   #if JUCE_MAC
    if (hook != nullptr) *hook = nullptr;
   #endif
    return numAllocations;
}

//==============================================================================
/** out = gain * in, `delay` samples later (reported as latency). Its knob changes nothing but what it saves. */
struct TestPlugin : juce::AudioPluginInstance
{
    struct Knob : HostedParameter
    {
        std::atomic<float> value { 0.0f };
        float getValue() const override { return value; }
        void setValue (float v) override { value = v; }
        float getDefaultValue() const override { return 0.0f; }
        juce::String getName (int) const override { return "Knob"; }
        juce::String getLabel() const override { return {}; }
        float getValueForText (const juce::String& text) const override { return text.getFloatValue(); }
        juce::String getParameterID() const override { return "knob"; }
    };
    Knob* knob = nullptr;
    float gain;
    int delay;
    juce::PluginDescription desc;
    std::vector<float> ring[2];
    int pos = 0;
    static inline int saves = -1;                // from 0 on: what it saves is another state each time

    TestPlugin (const juce::PluginDescription& d, float g, int n)
        : AudioPluginInstance (BusesProperties().withInput ("In", juce::AudioChannelSet::stereo()).withOutput ("Out", juce::AudioChannelSet::stereo())),
          gain (g), delay (n), desc (d)
    {
        setLatencySamples (delay);
        auto k = std::make_unique<Knob>();
        knob = k.get();
        addHostedParameter (std::move (k));
    }
    void fillInPluginDescription (juce::PluginDescription& d) const override { d = desc; }
    void prepareToPlay (double, int) override
    {
        for (auto& r : ring) r.assign ((size_t) delay + 1, 0.0f);
        pos = 0;
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& l) const override { return l.getMainInputChannelSet() == l.getMainOutputChannelSet(); }
    void processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override
    {
        int p = pos;
        for (int c = 0; c < juce::jmin (2, buf.getNumChannels()); ++c)
        {
            p = pos;
            auto* x = buf.getWritePointer (c);
            for (int i = 0; i < buf.getNumSamples(); ++i)
            {
                ring[c][(size_t) p] = x[i] * gain;
                p = (p + 1) % (delay + 1);
                x[i] = ring[c][(size_t) p];
            }
        }
        pos = p;
    }
    using AudioProcessor::processBlock;
    const juce::String getName() const override { return desc.name; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& mb) override
    {
        if (saves < 0 && juce::exactlyEqual (knob->getValue(), 0.0f)) return;
        const auto text = "knob " + juce::String (knob->getValue()) + (saves < 0 ? juce::String() : " state " + juce::String (++saves));
        mb.replaceAll (text.toRawUTF8(), text.getNumBytesAsUTF8());
    }
    /** Reports what it restores, as many plug-ins do. */
    void setStateInformation (const void* data, int size) override
    {
        knob->setValueNotifyingHost (juce::String::fromUTF8 ((const char*) data, size).fromFirstOccurrenceOf ("knob ", false, false).getFloatValue());
        updateHostDisplay (ChangeDetails().withProgramChanged (true).withNonParameterStateChanged (true));
    }
};

/** "Files" are "<gain>:<latency>". */
struct TestFormat : juce::AudioPluginFormat
{
    static juce::PluginDescription describe (float gain, int delay)
    {
        juce::PluginDescription d;
        d.name = "Gain " + juce::String (gain) + " / " + juce::String (delay);
        d.manufacturerName = "ST Test";
        d.pluginFormatName = "STTest";
        d.fileOrIdentifier = juce::String (gain) + ":" + juce::String (delay);
        d.numInputChannels = d.numOutputChannels = 2;
        return d;
    }
    juce::String getName() const override { return "STTest"; }
    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override {}
    bool fileMightContainThisPluginType (const juce::String& s) override { return s.containsChar (':'); }
    juce::String getNameOfPluginFromIdentifier (const juce::String& s) override { return s; }
    bool pluginNeedsRescanning (const juce::PluginDescription&) override { return false; }
    bool doesPluginStillExist (const juce::PluginDescription& d) override { return d.fileOrIdentifier.containsChar (':'); }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }
    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override { return {}; }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }
    void createPluginInstance (const juce::PluginDescription& d, double, int, PluginCreationCallback callback) override
    {
        callback (std::make_unique<TestPlugin> (d, d.fileOrIdentifier.upToFirstOccurrenceOf (":", false, false).getFloatValue(),
                                                d.fileOrIdentifier.fromFirstOccurrenceOf (":", false, false).getIntValue()), {});
    }
};

struct Fx { float gain = 1.0f; int delay = 0; bool bypassed = false, missing = false; };
using Chain = std::vector<Fx>;

juce::String uidOf (int band, int index) { return "slot" + juce::String (band) + juce::String (index); }

/** Puts the chains in as a session (not through addPlugin, which writes the user's "recent" list). */
void setChains (StSplitProcessor& p, const Chain& low, const Chain& high)
{
    juce::MemoryBlock mb;
    p.getStateInformation (mb);
    auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
    auto* state = xml->getChildByName ("STATE");
    state->deleteAllChildElementsWithTagName ("CHAINS");
    auto* chains = state->createNewChildElement ("CHAINS");
    int b = 0;
    for (auto* c : { &low, &high })
    {
        auto* band = chains->createNewChildElement ("BAND");
        for (int i = 0; i < (int) c->size(); ++i)
        {
            const auto& fx = (*c)[(size_t) i];
            auto* slot = band->createNewChildElement ("SLOT");
            slot->setAttribute ("uid", uidOf (b, i));
            slot->setAttribute ("bypass", fx.bypassed ? 1 : 0);
            auto d = TestFormat::describe (fx.gain, fx.delay);
            if (fx.missing) d.fileOrIdentifier = "gone";
            slot->addChildElement (d.createXml().release());
        }
        ++b;
    }
    juce::MemoryBlock edited;
    juce::AudioProcessor::copyXmlToBinary (*xml, edited);
    p.setStateInformation (edited.getData(), (int) edited.getSize());
    p.getChains().handlePendingChanges();

    b = 0;
    for (auto* c : { &low, &high })
    {
        const auto slots = p.getChains().getSlots (b++);
        bool ok = slots.size() == c->size();
        for (size_t i = 0; ok && i < slots.size(); ++i)
            ok = (slots[i].status == ChainHost::Status::ready) != (*c)[i].missing;
        if (! ok) check (false, "the test plug-ins run");   // or the checks after this mean nothing
    }
}

void setParam (StSplitProcessor& p, const juce::String& id, float plain)
{
    auto& prm = p.param (id);
    prm.setValueNotifyingHost (prm.convertTo0to1 (plain));
}

void setTaps (StSplitProcessor& p, bool on)
{
    p.chainInAnalyzer.setActive (on);
    p.chainOutAnalyzer.setActive (on);
}

void prepare (StSplitProcessor& p, int block, int channels = 2, double rate = 48000.0)
{
    p.setPlayConfigDetails (channels, channels, rate, block);
    p.prepareToPlay (rate, block);
}

/** Different noise and a tone left and right. */
juce::AudioBuffer<float> makeInput (int samples, int channels = 2)
{
    juce::AudioBuffer<float> b (channels, samples);
    juce::Random rng (5);
    for (int c = 0; c < channels; ++c)
        for (int i = 0; i < samples; ++i)
            b.setSample (c, i, (rng.nextFloat() - 0.5f) * 0.5f + 0.3f * std::sin ((float) i * 0.021f * (float) (c + 1)));
    return b;
}

struct Result { juce::AudioBuffer<float> audio; std::vector<float> in, out; };

/** Plays `input` through the plug-in and collects the taps. `each` runs before every block. */
Result play (StSplitProcessor& p, const juce::AudioBuffer<float>& input, int block, const std::function<void (int)>& each = {})
{
    Result r;
    r.audio.makeCopyOf (input);
    std::vector<float> scratch (1 << 15);
    auto drain = [&] (st::AnalyzerSource& s, std::vector<float>* to)
    {
        for (int n; (n = s.pull (scratch.data(), (int) scratch.size())) > 0;)
            if (to != nullptr) to->insert (to->end(), scratch.begin(), scratch.begin() + n);
    };
    drain (p.chainInAnalyzer, nullptr);
    drain (p.chainOutAnalyzer, nullptr);
    juce::MidiBuffer midi;
    for (int start = 0, k = 0; start < input.getNumSamples(); start += block, ++k)
    {
        if (each) each (k);
        const int n = juce::jmin (block, input.getNumSamples() - start);
        juce::AudioBuffer<float> view (r.audio.getArrayOfWritePointers(), r.audio.getNumChannels(), start, n);
        p.processBlock (view, midi);
        drain (p.chainInAnalyzer, &r.in);
        drain (p.chainOutAnalyzer, &r.out);
    }
    return r;
}

float peakOf (const std::vector<float>& v) { float m = 0.0f; for (auto x : v) m = juce::jmax (m, std::abs (x)); return m; }
float worst (const std::vector<float>& a, const std::vector<float>& b, int from = 0)
{
    if (a.size() != b.size() || a.empty()) return 1.0e9f;
    float m = 0.0f;
    for (size_t i = (size_t) from; i < a.size(); ++i) m = juce::jmax (m, std::abs (a[i] - b[i]));
    return m;
}
bool sameAudio (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    for (int c = 0; c < a.getNumChannels(); ++c)
        if (std::memcmp (a.getReadPointer (c), b.getReadPointer (c), sizeof (float) * (size_t) a.getNumSamples()) != 0) return false;
    return true;
}
/** Both taps ran all the time, hold a signal and are the same bits. */
bool identicalTaps (const Result& r)
{
    return (int) r.in.size() == r.audio.getNumSamples() && r.in == r.out && peakOf (r.in) > 0.1f;
}

/** The mono bands as the split makes them (an own crossover). */
std::array<std::vector<float>, 2> splitMono (const juce::AudioBuffer<float>& input, float hz, st::dsp::Crossover::Slope slope)
{
    const int n = input.getNumSamples(), ch = input.getNumChannels();
    st::dsp::Crossover x;
    x.prepare (48000.0, n, ch);
    x.setNumBands (2);
    x.setSlope (slope);
    x.setCrossoverFrequency (0, hz);
    x.reset();
    std::array<juce::AudioBuffer<float>, st::dsp::Crossover::kMaxBands> bands;
    for (auto& b : bands) b.setSize (ch, n);
    juce::AudioBuffer<float> in;
    in.makeCopyOf (input);
    x.process (in, bands.data(), n);
    std::array<std::vector<float>, 2> mono;
    for (int b = 0; b < 2; ++b)
        for (int i = 0; i < n; ++i)
            mono[(size_t) b].push_back (ch > 1 ? 0.5f * (bands[(size_t) b].getSample (0, i) + bands[(size_t) b].getSample (1, i)) : bands[(size_t) b].getSample (0, i));
    return mono;
}

//==============================================================================
void testIdentical()
{
    const auto input = makeInput (24000);
    {
        StSplitProcessor p;
        prepare (p, 512);
        check (! p.chainInAnalyzer.isActive() && ! p.chainOutAnalyzer.isActive(), "the taps are off in a new instance");
        const auto off = play (p, input, 512);
        check (off.in.empty() && off.out.empty() && p.chainInAnalyzer.getHistoryPosition() == 0 && p.chainOutAnalyzer.getHistoryPosition() == 0,
               "nothing is written while they are off");
        setTaps (p, true);
        for (int block : { 1, 7, 64, 333, 512, 2048 })   // 2048: more than was announced
            check (identicalTaps (play (p, input, block)), "empty chains, block size " + juce::String (block) + ": both taps the same, sample for sample");
        setParam (p, ids::band (0, "mix"), 37.0f);
        setParam (p, ids::mix, 61.0f);
        check (identicalTaps (play (p, input, 512)), "... also with partial mix");
    }

    auto same = [&] (const juce::String& what, const Chain& low, const Chain& high, const std::function<void (StSplitProcessor&)>& setup = {}, int channels = 2)
    {
        StSplitProcessor p;
        prepare (p, 512, channels);
        setChains (p, low, high);
        if (setup) setup (p);
        prepare (p, 512, channels);   // no ramps from the settings before
        setTaps (p, true);
        check (identicalTaps (play (p, makeInput (24000, channels), 200)), what);
    };
    same ("bypassed slots: both taps the same", { { 0.5f, 100, true } }, { { 2.0f, 0, true }, { 0.1f, 30, true } });
    same ("bypassed bands (their latency stays): both taps the same", { { 0.5f, 100 } }, { { 2.0f, 333 } }, [] (StSplitProcessor& p)
    {
        setParam (p, ids::band (0, "bypass"), 1.0f);
        setParam (p, ids::band (1, "bypass"), 1.0f);
    });
    same ("missing plug-ins: both taps the same", { { 0.5f, 0, false, true } }, { { 0.5f, 0, false, true } });
    same ("one empty band, one with a latency only: both taps the same", {}, { { 1.0f, 777 } });
    same ("plug-ins that only delay, different latencies, partial mix: both taps the same", { { 1.0f, 100 }, { 1.0f, 33 } }, { { 1.0f, 37 } }, [] (StSplitProcessor& p)
    {
        setParam (p, ids::band (0, "mix"), 50.0f);
        setParam (p, ids::mix, 70.0f);
    });
    same ("Mix at 0 %: both taps the same", { { 0.5f, 10 } }, { { 3.0f, 90 } }, [] (StSplitProcessor& p) { setParam (p, ids::mix, 0.0f); });
    same ("mono track, empty chains: both taps the same", {}, {}, {}, 1);
    same ("mono track, unequal latencies: both taps the same", { { 1.0f, 12 } }, { { 1.0f, 480 } }, {}, 1);

    // a chain that can't run (it is being edited): nothing is changed, so nothing shows
    {
        struct Stuck : BandProcessor
        {
            int getBandLatency (int band) const noexcept override { return band == 0 ? 64 : 9; }
            bool processBand (int, juce::AudioBuffer<float>& b, int) noexcept override { b.clear(); return false; }
        } stuck;
        Engine e;
        e.prepare (48000.0, 256, 2, 4800);
        e.setSettings ({});
        e.reset();
        bool equal = true;
        float peak = 0.0f;
        auto buf = makeInput (256);
        for (int b = 0; b < 40; ++b)
        {
            buf = makeInput (256);
            e.process (buf, 256, &stuck, true);
            equal = equal && std::equal (e.getChainInTap(), e.getChainInTap() + 256, e.getChainOutTap());
            peak = juce::jmax (peak, std::abs (e.getChainInTap()[100]));
        }
        check (equal && peak > 0.0f, "a chain that can't run this block: both taps the same");
    }
}

/** Gain plug-ins with latencies: the taps against a model made of the bare crossover. */
void testDifference()
{
    const auto input = makeInput (24000);
    struct Case { const char* name; Fx low, high; float lowMix, highMix, mix; };
    const Case cases[] = {
        { "gain in the low band",                         { 0.5f, 0 },   { 1.0f, 0 },     100.0f, 100.0f, 100.0f },
        { "gain in both bands, partial mixes",            { 0.25f, 0 },  { 2.0f, 0 },     60.0f,  80.0f,  85.0f },
        { "low band later",                               { 0.5f, 137 }, { 2.0f, 0 },     100.0f, 100.0f, 100.0f },
        { "unequal latencies, partial mixes",             { 0.5f, 100 }, { -1.5f, 1337 }, 50.0f,  75.0f,  90.0f },
        { "latency of more than a block and a second",    { 0.0f, 3 },   { 2.0f, 9000 },  100.0f, 30.0f,  100.0f },
    };
    for (const auto& c : cases)
    {
        StSplitProcessor p;
        prepare (p, 256);
        setParam (p, ids::crossover (0), 700.0f);
        setParam (p, ids::band (0, "mix"), c.lowMix);
        setParam (p, ids::band (1, "mix"), c.highMix);
        setParam (p, ids::mix, c.mix);
        setChains (p, { c.low }, { c.high });
        prepare (p, 256);   // a clean start with those settings
        setTaps (p, true);
        const auto r = play (p, input, 256);

        const auto bands = splitMono (input, 700.0f, st::dsp::Crossover::Slope::db24);
        const int total = juce::jmax (c.low.delay, c.high.delay);
        const float lowM = c.lowMix * c.mix * 1.0e-4f, highM = c.highMix * c.mix * 1.0e-4f;
        std::vector<float> in ((size_t) input.getNumSamples(), 0.0f), out = in;
        for (int i = total; i < input.getNumSamples(); ++i)
        {
            const float l = bands[0][(size_t) (i - total)], h = bands[1][(size_t) (i - total)];
            in[(size_t) i] = l + h;
            out[(size_t) i] = l + lowM * (c.low.gain * l - l) + h + highM * (c.high.gain * h - h);
        }
        const float ei = worst (r.in, in, total), eo = worst (r.out, out, total);
        check (p.getLatencySamples() == total && ei < 2.0e-6f && eo < 2.0e-6f && worst (in, out) > 0.05f,
               juce::String (c.name) + ": both taps as calculated, aligned (errors " + juce::String (ei, 8) + ", " + juce::String (eo, 8) + ")");

        // with Level, gains and solo at rest, the "after" tap is the plug-in's own output
        std::vector<float> mono;
        for (int i = 0; i < input.getNumSamples(); ++i) mono.push_back (0.5f * (r.audio.getSample (0, i) + r.audio.getSample (1, i)));
        check (worst (r.out, mono, total) < 2.0e-6f, "... and \"after\" is what is heard");

        // Level, mute / solo and the output gain: in neither
        prepare (p, 256);
        setParam (p, ids::band (0, "level"), -9.0f);
        setParam (p, ids::band (1, "level"), 7.0f);
        setParam (p, ids::band (0, "mute"), 1.0f);
        setParam (p, ids::band (1, "solo"), 1.0f);
        setParam (p, ids::outputGain, -5.0f);
        prepare (p, 256);
        const auto muted = play (p, input, 256);
        check (muted.in == r.in && muted.out == r.out && ! sameAudio (muted.audio, r.audio), "... Level, mute / solo and Output leave both taps alone");
    }

    // the input gain is in both
    {
        StSplitProcessor p;
        prepare (p, 256);
        setTaps (p, true);
        const auto a = play (p, input, 256);
        setParam (p, ids::inputGain, 6.0f);
        prepare (p, 256);
        const auto b = play (p, input, 256);
        check (std::abs (peakOf (b.in) / peakOf (a.in) - st::dsp::dbToGain (6.0f)) < 1.0e-4f && b.in == b.out, "the input gain is in both taps");
    }
}

/** Taps on, off or switched while playing: the audio has the same bits and the latency is the same. */
void testAudioUnchanged()
{
    const auto input = makeInput (48000);
    for (int block : { 1, 13, 64, 480, 512, 1500 })
    {
        auto run = [&] (int mode)
        {
            StSplitProcessor p;
            prepare (p, 512);
            setChains (p, { { 0.7f, 100 }, { 1.2f, 0 } }, { { 0.0f, 0, true }, { -0.8f, 911 } });
            setParam (p, ids::band (0, "mix"), 64.0f);
            setParam (p, ids::band (1, "level"), 3.0f);
            setParam (p, ids::outputGain, -2.0f);
            prepare (p, 512);
            setTaps (p, mode == 1);
            auto r = play (p, input, block, [&] (int k)
            {
                if (mode == 2) { p.chainInAnalyzer.setActive (k % 5 < 3); p.chainOutAnalyzer.setActive (k % 7 < 4); }
                if (k == 20) setParam (p, ids::band (0, "level"), -6.0f);
                if (k == 30) setParam (p, ids::band (1, "bypass"), 1.0f);
                if (k == 40) setParam (p, ids::band (1, "mix"), 20.0f);
                if (k == 45) setParam (p, ids::band (1, "bypass"), 0.0f);
            });
            return std::make_pair (std::move (r.audio), p.getLatencySamples());
        };
        const auto off = run (0), on = run (1), switching = run (2);
        check (off.first.getMagnitude (0, input.getNumSamples()) > 0.1f && sameAudio (off.first, on.first) && sameAudio (off.first, switching.first)
                   && off.second == 911 && on.second == 911 && switching.second == 911,
               "block size " + juce::String (block) + ": audio bit-identical with the taps off, on and switching; same latency");
    }
}

/** Switching the taps off and on again later must not bring back what was on its way. */
void testRestart()
{
    struct Uneven : BandProcessor
    {
        int getBandLatency (int band) const noexcept override { return band == 0 ? 2000 : 0; }
        bool processBand (int, juce::AudioBuffer<float>&, int) noexcept override { return true; }
    } chains;
    Engine e;
    e.prepare (48000.0, 256, 2, 4800);
    EngineSettings s;
    s.crossovers[0] = 400.0f;
    e.setSettings (s);
    e.reset();
    auto noise = makeInput (256);
    for (int b = 0; b < 8; ++b) { juce::AudioBuffer<float> io; io.makeCopyOf (noise); e.process (io, 256, &chains, true); }
    juce::AudioBuffer<float> silence (2, 256);
    for (int b = 0; b < 400; ++b) { silence.clear(); e.process (silence, 256, &chains, false); }
    float peak = 0.0f;
    for (int b = 0; b < 20; ++b)
    {
        silence.clear();
        e.process (silence, 256, &chains, true);
        for (int i = 0; i < 256; ++i) peak = juce::jmax (peak, std::abs (e.getChainInTap()[i]), std::abs (e.getChainOutTap()[i]));
    }
    check (peak < 1.0e-6f, "taps switched on again start clean");

    // a plug-in with a latency comes and goes while the taps run (it starts empty: until its own delay has passed, that is
    // a real, audible difference)
    StSplitProcessor p;
    prepare (p, 256);
    setTaps (p, true);
    const auto input = makeInput (24000);
    bool aligned = true;
    for (auto& chain : { Chain { { 1.0f, 500 } }, Chain {}, Chain { { 1.0f, 64 }, { 1.0f, 4000 } } })
    {
        setChains (p, chain, {});
        const auto r = play (p, input, 256);
        aligned = aligned && worst (r.in, r.out, p.getLatencySamples()) <= 0.0f && peakOf (r.in) > 0.1f && peakOf (r.in) < 2.0f;
    }
    check (aligned, "latency changes while the taps run: aligned as soon as the new plug-in's own delay has passed");
}

void testHistoryRecipe()
{
    // what PluginProcessor.h tells readers to do, while another thread plays
    StSplitProcessor p;
    prepare (p, 128);
    setChains (p, { { 1.0f, 300 } }, {});   // a pure delay: the taps must be identical
    prepare (p, 128);
    setTaps (p, true);
    std::atomic<bool> stop { false };
    std::thread audio ([&]
    {
        const auto input = makeInput (128);
        juce::AudioBuffer<float> buf (2, 128);
        juce::MidiBuffer midi;
        while (! stop.load())
        {
            buf.makeCopyOf (input, true);
            p.processBlock (buf, midi);
            std::this_thread::sleep_for (std::chrono::microseconds (100));
        }
    });
    constexpr int n = 2048;
    std::vector<float> a (n), b (n);
    int reads = 0, different = 0;
    float peak = 0.0f;
    const auto end = juce::Time::getMillisecondCounterHiRes() + 400.0;
    while (juce::Time::getMillisecondCounterHiRes() < end)
    {
        const auto w = p.chainOutAnalyzer.getHistoryPosition();
        if (w < 4 * n) continue;
        p.chainInAnalyzer.readFrom (w - n, a.data(), n);
        p.chainOutAnalyzer.readFrom (w - n, b.data(), n);
        ++reads;
        if (a != b) ++different;
        peak = juce::jmax (peak, peakOf (a));
        p.getChains().readSlotPeak (uidOf (0, 0));
        std::this_thread::sleep_for (std::chrono::microseconds (50));
    }
    stop = true;
    audio.join();
    check (reads > 100 && different == 0 && peak > 0.1f, "reading both histories while audio runs gives the same samples (" + juce::String (reads) + " reads, " + juce::String (different) + " off)");
}

//==============================================================================
void testSlotPeaks()
{
    StSplitProcessor p;
    prepare (p, 512);
    auto& chains = p.getChains();
    setParam (p, ids::crossover (0), 700.0f);
    setChains (p, { { 0.5f, 0 }, { 4.0f, 20 }, { 3.0f, 0, true }, { 1.0f, 0, false, true } }, { { -0.25f, 0 } });
    setParam (p, ids::band (0, "level"), -12.0f);
    setParam (p, ids::band (0, "mix"), 30.0f);
    prepare (p, 512);
    auto peak = [&] (int b, int i) { return chains.readSlotPeak (uidOf (b, i)); };
    check (juce::exactlyEqual (peak (0, 0), 0.0f), "slot peak: 0 before anything was played");

    const int total = 5000, block = 333;
    const auto input = makeInput (total);
    play (p, input, block);

    // the louder channel of the bare band, times the gains
    st::dsp::Crossover x;
    x.prepare (48000.0, total, 2);
    x.setNumBands (2);
    x.setSlope (st::dsp::Crossover::Slope::db24);
    x.setCrossoverFrequency (0, 700.0f);
    x.reset();
    std::array<juce::AudioBuffer<float>, st::dsp::Crossover::kMaxBands> bands;
    for (auto& b : bands) b.setSize (2, total);
    juce::AudioBuffer<float> in;
    in.makeCopyOf (input);
    x.process (in, bands.data(), total);
    const float low = bands[0].getMagnitude (0, total), lowEarly = bands[0].getMagnitude (0, total - 20), high = bands[1].getMagnitude (0, total);

    const float a = peak (0, 0), b = peak (0, 1), c = peak (0, 2), d = peak (0, 3), e = peak (1, 0);
    check (std::abs (a - 0.5f * low) < 1.0e-5f && std::abs (b - 2.0f * lowEarly) < 1.0e-5f && std::abs (e - 0.25f * high) < 1.0e-5f,
           "slot peak: the loudest sample each plug-in put out over all blocks (" + juce::String (a, 4) + ", " + juce::String (b, 4) + ", " + juce::String (e, 4) + "), before Mix and Level");
    check (juce::exactlyEqual (c, 0.0f) && juce::exactlyEqual (d, 0.0f) && juce::exactlyEqual (chains.readSlotPeak ("nobody"), 0.0f), "slot peak: 0 for a bypassed, a missing and an unknown slot");
    check (juce::exactlyEqual (peak (0, 0), 0.0f) && juce::exactlyEqual (peak (0, 1), 0.0f), "slot peak: reading resets it");

    play (p, input, block);
    chains.setSlotBypassed (uidOf (0, 0), true);
    check (juce::exactlyEqual (peak (0, 0), 0.0f), "slot peak: 0 as soon as the slot is bypassed");
    chains.setSlotBypassed (uidOf (0, 0), false);
    play (p, input, block);
    chains.setSlotBypassed (uidOf (0, 0), true);    // not read meanwhile
    chains.setSlotBypassed (uidOf (0, 0), false);
    check (juce::exactlyEqual (peak (0, 0), 0.0f), "slot peak: nothing left over when it is switched on again");
    play (p, input, block);
    check (peak (0, 0) > 0.0f, "slot peak: back with the next blocks");
    chains.moveSlot (uidOf (0, 0), 1, 0);
    play (p, input, block);
    check (std::abs (peak (0, 0) - 0.5f * high) < 0.02f, "slot peak: follows a slot to the other band");
    setParam (p, ids::band (1, "bypass"), 1.0f);
    play (p, input, block);
    peak (0, 0);
    play (p, input, block);
    check (juce::exactlyEqual (peak (0, 0), 0.0f), "slot peak: 0 while the whole band is bypassed (its chain doesn't run)");
}

void testAllocations()
{
    check (allocationsIn ([] { int* volatile i = new int (3); delete i; }) > 0, "the allocation counter sees operator new");
   #if JUCE_MAC
    const int seen = allocationsIn ([] { void* volatile m = std::malloc (100); std::free (m); });
    std::cout << "  " << (seen > 0 ? "(it sees malloc, too)" : "(malloc itself can't be counted on this macOS)") << "\n";
   #endif

    StSplitProcessor p;
    prepare (p, 512);
    setChains (p, { { 0.5f, 100 }, { 1.1f, 0 } }, { { 2.0f, 3000 } });
    prepare (p, 512);
    const auto input = makeInput (2048);
    juce::AudioBuffer<float> buf (2, 2048);
    juce::MidiBuffer midi;
    int count = 0;
    for (int b = 0; b < 400; ++b)
    {
        setTaps (p, b % 50 > 10);
        const int n = std::array { 512, 1, 37, 2048, 64 }[(size_t) (b % 5)];
        buf.makeCopyOf (input, true);
        juce::AudioBuffer<float> view (buf.getArrayOfWritePointers(), 2, n);
        count += allocationsIn ([&] { p.processBlock (view, midi); });
    }
    check (count == 0, "no allocation in processBlock with the taps on, off and switching (" + juce::String (count) + ")");
}

/** The settings of the plug-ins inside go into the state after a restore, and while the host saves: it must not ask to save again for
    that, but it must when a chain is changed. */
/** A host that counts how often it is told that there is something to save. */
struct Told : juce::AudioProcessorListener
{
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override { times += d.nonParameterStateChanged; }
    int count (double seconds = 0.3) { st::pumpMessages (seconds); return std::exchange (times, 0); }
    int times = 0;
};

void testHostNotice()
{
    Told host;
    StSplitProcessor p;
    prepare (p, 512);
    st::pumpMessages (0.05);
    p.addListener (&host);
    TestPlugin::saves = 0;
    setChains (p, { { 0.5f, 0 }, { 2.0f, 0 } }, { { 1.5f, 0 } });
    int n = host.count();
    check (n == 0, "a session with plug-ins in it: the host isn't told of a change (" + juce::String (n) + ")");
    juce::MemoryBlock mb;
    for (int i = 0; i < 2; ++i)
    {
        const int before = TestPlugin::saves;
        p.getStateInformation (mb);
        n = host.count();
        check (n == 0 && TestPlugin::saves > before, "nor when it saves, whatever they save by then (" + juce::String (n) + ")");
    }
    p.getChains().setSlotBypassed (uidOf (0, 0), true);
    n = host.count();
    check (n == 1, "of a plug-in that is switched off it is, once (" + juce::String (n) + ")");
    p.undoLastStep();
    n = host.count();
    check (n == 1, "and of undo (" + juce::String (n) + ")");
    p.getChains().removeSlot (uidOf (0, 1));
    n = host.count();
    check (n == 1, "and of one that is taken out (" + juce::String (n) + ")");
    p.removeListener (&host);
    TestPlugin::saves = -1;
}

/** What the user does in a hosted plug-in's window is an edit of the project; what the plug-in does by itself isn't. */
void testHostedEdits()
{
    Told host;
    StSplitProcessor p;
    prepare (p, 512);
    st::pumpMessages (0.05);
    p.addListener (&host);
    TestPlugin::saves = -1;
    setChains (p, { { 0.5f, 0 }, { 2.0f, 0 } }, { { 1.5f, 0 } });
    auto knobOf = [&p] (const juce::String& uid) { return dynamic_cast<TestPlugin*> (p.getChains().getInstance (uid))->knob; };
    auto* knob = knobOf (uidOf (0, 0));
    host.count();

    knob->beginChangeGesture();
    double before = juce::Time::getMillisecondCounterHiRes(), longest = 0.0;
    for (int i = 1; i <= 30; ++i)
    {
        knob->setValueNotifyingHost ((float) i / 40.0f);
        st::pumpMessages (0.04);
        const double now = juce::Time::getMillisecondCounterHiRes();
        longest = juce::jmax (longest, now - std::exchange (before, now));
    }
    knob->endChangeGesture();
    const int meanwhile = std::exchange (host.times, 0);
    int n = host.count (0.8);
    // (a computer that is busy may stand still for a moment: that looks like a rest)
    check ((meanwhile == 0 || longest > 200.0) && n == 1, "a knob turned for 1.2 s in a plug-in: the host is told once, when it has come to rest (" + juce::String (meanwhile) + ", then " + juce::String (n) + ")");
    n = host.count (1.2);
    check (n == 0, "and not again (" + juce::String (n) + ")");
    check (p.apvts.state.getChildWithName ("CHAINS").getChild (0).getChild (0)["state"].toString().isNotEmpty(), "the state holds it");

    knob->beginChangeGesture();
    knob->setValueNotifyingHost (0.9f);
    knob->setValueNotifyingHost (0.75f);
    knob->endChangeGesture();
    n = host.count (0.8);
    check (n == 0, "one that is back where it was is nothing to save (" + juce::String (n) + ")");

    std::thread ([knob] { knob->beginChangeGesture(); knob->setValueNotifyingHost (0.5f); knob->endChangeGesture(); }).join();
    n = host.count (1.6);
    check (n == 1, "told as well if the plug-in says it on another thread (" + juce::String (n) + ")");

    // What comes without a gesture: only the window knows whether it is the user
    struct Window : ChainHost::Listener
    {
        bool isUserIn (const juce::String& uid) const override { return inUse && uid == uidOf (0, 0); }
        bool inUse = false;
    } window;
    p.getChains().addListener (&window);
    auto report = [&] (float value)
    {
        knob->setValueNotifyingHost (value);
        p.getChains().getInstance (uidOf (0, 0))->updateHostDisplay (juce::AudioProcessorListener::ChangeDetails().withProgramChanged (true).withNonParameterStateChanged (true));
    };
    report (0.1f);
    n = host.count (1.2);
    check (n == 0, "what a plug-in changes by itself isn't told (" + juce::String (n) + ")");
    window.inUse = true;
    knobOf (uidOf (0, 1))->setValueNotifyingHost (0.3f);
    n = host.count (1.2);
    check (n == 0, "nor in one plug-in while the user is in another's window (" + juce::String (n) + ")");
    report (0.2f);
    n = host.count (0.8);
    check (n == 1, "a preset picked in its window is, once (" + juce::String (n) + ")");

    // From here on what a plug-in saves is another state each time, so whatever is written the wrong way is told
    TestPlugin::saves = 0;
    juce::MemoryBlock session;
    p.getStateInformation (session);
    n = host.count();
    check (n == 0, "saving isn't told while the user is in a window (" + juce::String (n) + ")");
    knob->beginChangeGesture();
    knob->setValueNotifyingHost (0.6f);
    knob->endChangeGesture();
    p.setStateInformation (session.getData(), (int) session.getSize());
    n = host.count (1.2);
    check (n == 0 && std::abs (knobOf (uidOf (0, 0))->getValue() - 0.2f) < 1.0e-6f && knobOf (uidOf (0, 0)) == knob,
           "nor a session restored into plug-ins that are there and report it, also right after an edit (" + juce::String (n) + ")");
    window.inUse = false;

    for (float bands : { 3.0f, 2.0f, 3.0f })     // the third band's plug-in is unloaded with it, and loaded again
    {
        setParam (p, ids::numBands, bands);
        setParam (p, ids::mix, bands * 20.0f);
        setParam (p, ids::band (0, "level"), bands);
        setParam (p, ids::bypass, bands - 2.0f);
        n = host.count (1.2);
        check (n == 0, "nor ST Split's own parameters when the host moves them, " + juce::String (bands) + " bands (" + juce::String (n) + ")");
        if (p.getChains().getNumSlots (1) == 0) continue;
        p.getChains().moveSlot (uidOf (1, 0), 2, 0);
        host.count();
    }

    knob->beginChangeGesture();
    knob->setValueNotifyingHost (0.8f);
    knob->endChangeGesture();
    p.getStateInformation (session);
    n = host.count (1.2);
    check (n == 1, "an edit is told, and once, if the host saves before it has come to rest (" + juce::String (n) + ")");
    p.getStateInformation (session);
    n = host.count();
    check (n == 0, "but not the next time it saves (" + juce::String (n) + ")");

    p.getChains().removeListener (&window);
    p.removeListener (&host);
    TestPlugin::saves = -1;
}

void testCost()
{
    for (int block : { 64, 512 })
        for (bool latency : { false, true })
        {
            StSplitProcessor p;
            prepare (p, block);
            if (latency) setChains (p, { { 0.5f, 4096 } }, { { 1.5f, 0 } });
            prepare (p, block);
            const auto input = makeInput (48000);
            juce::AudioBuffer<float> buf;
            juce::MidiBuffer midi;
            double best[2] = { 1.0e9, 1.0e9 };
            for (int round = 0; round < 40; ++round)
            {
                const int on = round & 1;
                setTaps (p, on != 0);
                buf.makeCopyOf (input);
                const auto t0 = juce::Time::getHighResolutionTicks();
                for (int start = 0; start + block <= 48000; start += block)
                {
                    juce::AudioBuffer<float> view (buf.getArrayOfWritePointers(), 2, start, block);
                    p.processBlock (view, midi);
                }
                best[on] = juce::jmin (best[on], juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0));
                std::vector<float> sink (1 << 15);
                p.chainInAnalyzer.pull (sink.data(), 1 << 15);   // keep the FIFOs moving as a display does
                p.chainInAnalyzer.pull (sink.data(), 1 << 15);
                p.chainOutAnalyzer.pull (sink.data(), 1 << 15);
                p.chainOutAnalyzer.pull (sink.data(), 1 << 15);
            }
            std::cout << "  CPU at 48 kHz, blocks of " << block << (latency ? ", bands 4096 samples apart" : ", empty chains") << ": taps off " << juce::String (best[0] * 100.0, 3)
                      << "%, on " << juce::String (best[1] * 100.0, 3) << "% of one core\n";
            check (best[1] - best[0] < 0.005, "the taps cost less than 0.5% of a core");
        }
}
} // namespace

/** Returns the number of failures. Needs a ScopedJuceInitialiser_GUI. */
int runTapTests()
{
    std::cout << "Changes taps and slot meters\n";
    failures = 0;
    juce::SharedResourcePointer<PluginCatalog> catalog;   // keeps the test format registered
    catalog->getFormatManager().addFormat (std::make_unique<TestFormat>());
    testIdentical();
    testDifference();
    testAudioUnchanged();
    testRestart();
    testHistoryRecipe();
    testSlotPeaks();
    testAllocations();
    testHostNotice();
    testHostedEdits();
    testCost();
    return failures;
}
