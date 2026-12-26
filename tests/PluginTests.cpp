// Whole-plugin tests (engine alignment, hosting, state, stress) and editor snapshots.
// Hosts Apple's built-in Audio Units on macOS and the little VST3s of fixture/ elsewhere.
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ui/PluginBrowser.h"
#include <st_shell/testing/st_test_app.h>
#include <st_shell/testing/st_gestures.h>
#include <st_shell/testing/st_load.h>

using namespace stsplit;

namespace
{
int failures = 0;
void check (bool ok, const juce::String& what)
{
    std::cout << (ok ? "  ok   " : "  FAIL ") << what << "\n";
    if (! ok) ++failures;
}

void setParam (StSplitProcessor& p, const juce::String& id, float plain)
{
    auto& prm = p.param (id);
    prm.setValueNotifyingHost (prm.convertTo0to1 (plain));
}

void fillNoise (juce::AudioBuffer<float>& buf, juce::Random& rng, int offset)
{
    for (int c = 0; c < buf.getNumChannels(); ++c)
        for (int i = 0; i < buf.getNumSamples(); ++i)
            buf.setSample (c, i, (rng.nextFloat() * 2.0f - 1.0f) * 0.25f + 0.3f * std::sin ((float) (offset + i) * 0.031f * (float) (c + 1)));
}

float runNoise (StSplitProcessor& p, int blocks, int blockSize, bool& finite)
{
    juce::AudioBuffer<float> buf (2, blockSize);
    juce::Random rng (1);
    juce::MidiBuffer midi;
    float peak = 0.0f;
    for (int b = 0; b < blocks; ++b)
    {
        fillNoise (buf, rng, b * blockSize);
        p.processBlock (buf, midi);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < blockSize; ++i)
            {
                const float v = buf.getSample (c, i);
                if (! std::isfinite (v)) finite = false;
                peak = juce::jmax (peak, std::abs (v));
            }
    }
    return peak;
}

/** A chain that delays one band by a fixed number of samples (reporting it as latency), or fails to run. */
struct FakeChains : BandProcessor
{
    int delayedBand = 0, delay = 0;
    bool fail = false;
    std::vector<std::vector<float>> history;   // per channel ring

    void prepare (int maxDelay) { history.assign (2, std::vector<float> ((size_t) maxDelay + 1, 0.0f)); pos = 0; }
    int getBandLatency (int band) const noexcept override { return band == delayedBand ? delay : 0; }
    bool processBand (int band, juce::AudioBuffer<float>& buf, int n) noexcept override
    {
        if (fail) return false;
        if (band != delayedBand || delay == 0) return true;
        const int size = (int) history[0].size();
        int startPos = pos;
        for (int c = 0; c < buf.getNumChannels(); ++c)
        {
            int w = startPos;
            auto* x = buf.getWritePointer (c);
            for (int i = 0; i < n; ++i)
            {
                history[(size_t) c][(size_t) w] = x[i];
                x[i] = history[(size_t) c][(size_t) ((w - delay + size) % size)];
                w = (w + 1) % size;
            }
        }
        pos = (startPos + n) % size;
        return true;
    }
    int pos = 0;
};

std::vector<float> renderEngine (Engine& e, BandProcessor* chains, int total, int block, int seed = 3)
{
    juce::AudioBuffer<float> buf (2, block);
    juce::Random rng (seed);
    std::vector<float> out;
    for (int start = 0; start < total; start += block)
    {
        fillNoise (buf, rng, start);
        e.process (buf, block, chains);
        for (int i = 0; i < block; ++i) out.push_back (buf.getSample (0, i));
    }
    return out;
}

void engineTests()
{
    std::cout << "Engine\n";

    // ---- The split sums back flat (Linkwitz-Riley allpass) at every slope.
    for (int slope = 0; slope < 3; ++slope)
    {
        Engine e;
        e.prepare (48000.0, 512, 1, 4800);
        EngineSettings s;
        s.slope = (st::dsp::Crossover::Slope) slope;
        s.crossovers[0] = 400.0f;
        e.setSettings (s);
        e.reset();

        constexpr int order = 14, size = 1 << order;
        juce::AudioBuffer<float> buf (1, 512);
        std::vector<float> ir;
        for (int start = 0; start < size; start += 512)
        {
            buf.clear();
            if (start == 0) buf.setSample (0, 0, 1.0f);
            e.process (buf, 512, nullptr);
            for (int i = 0; i < 512; ++i) ir.push_back (buf.getSample (0, i));
        }
        juce::dsp::FFT fft (order);
        std::vector<float> data ((size_t) size * 2, 0.0f);
        std::copy (ir.begin(), ir.end(), data.begin());
        fft.performFrequencyOnlyForwardTransform (data.data());
        float worst = 0.0f;
        for (int k = 1; k < size / 2; ++k)
            worst = juce::jmax (worst, std::abs (juce::Decibels::gainToDecibels (data[(size_t) k], -200.0f)));
        check (worst < 0.05f, "slope " + juce::String (slope) + ": bands sum flat (max dev " + juce::String (worst, 4) + " dB)");
    }

    // ---- A chain with latency on one band: every band (and the dry part of partial mixes) stays aligned,
    //      so the result equals the plain split delayed by the chain latency.
    for (int delayedBand = 0; delayedBand < 2; ++delayedBand)
        for (float bandMix : { 1.0f, 0.5f })
        {
            const int delay = 137, total = 48000, block = 256;
            EngineSettings s;
            s.crossovers[0] = 700.0f;
            s.mix = 0.8f;
            for (auto& b : s.bands) b.mix = bandMix;

            Engine ref, test;
            for (auto* e : { &ref, &test }) { e->prepare (48000.0, block, 2, 4800); e->setSettings (s); e->reset(); }
            FakeChains chains;
            chains.prepare (4800);
            chains.delayedBand = delayedBand;
            chains.delay = delay;

            const auto a = renderEngine (ref, nullptr, total, block);
            const auto b = renderEngine (test, &chains, total, block);
            float err = 0.0f;
            for (int i = delay; i < total; ++i)
                err = juce::jmax (err, std::abs (b[(size_t) i] - a[(size_t) (i - delay)]));
            check (test.getLatencySamples() == delay && err < 1.0e-4f,
                   "band " + juce::String (delayedBand) + " latency " + juce::String (delay) + ", band mix " + juce::String (bandMix)
                   + ": aligned (max err " + juce::String (err, 7) + ")");
        }

    // ---- Chain can't run (edit in progress): output stays the aligned, unprocessed split.
    {
        const int delay = 64, total = 9600, block = 128;
        EngineSettings s;
        Engine ref, test;
        for (auto* e : { &ref, &test }) { e->prepare (48000.0, block, 2, 4800); e->setSettings (s); e->reset(); }
        FakeChains chains;
        chains.prepare (4800);
        chains.delay = delay;
        chains.fail = true;
        const auto a = renderEngine (ref, nullptr, total, block);
        const auto b = renderEngine (test, &chains, total, block);
        float err = 0.0f;
        for (int i = delay; i < total; ++i)
            err = juce::jmax (err, std::abs (b[(size_t) i] - a[(size_t) (i - delay)]));
        check (err < 1.0e-4f, "skipped chain falls back to the aligned dry band (max err " + juce::String (err, 7) + ")");
    }

    // ---- Mute both bands = silence, solo works through the processor too (below).
    {
        Engine e;
        e.prepare (48000.0, 256, 2, 4800);
        EngineSettings s;
        for (auto& b : s.bands) b.audible = false;
        e.setSettings (s);
        e.reset();
        const auto out = renderEngine (e, nullptr, 4096, 256);
        float peak = 0.0f;
        for (auto v : out) peak = juce::jmax (peak, std::abs (v));
        check (peak < 1.0e-6f, "both bands muted -> silence");
    }
}

#if JUCE_MAC
/** One of Apple's Audio Units by subtype: "nbeq", "lmtr" (has latency), "dist", "dely". */
std::optional<juce::PluginDescription> findTestEffect (const juce::String& subtype)
{
    for (auto& d : listAudioUnitEffects())
        if (d.fileOrIdentifier.endsWith ("," + subtype + ",appl")) return d;
    return std::nullopt;
}

/** A VST3 to host: the installed ST Sat. */
juce::File testVst3()
{
    return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Audio/Plug-Ins/VST3/ST Sat.vst3");
}
#else
juce::File fixtureBundle (const juce::String& name)
{
    for (const auto& e : juce::RangedDirectoryIterator (juce::File (STSPLIT_FIXTURES), true, name + ".vst3", juce::File::findDirectories))
        return e.getFile();
    return {};
}

/** The fixture that stands in for Apple's effect of that subtype. */
std::optional<juce::PluginDescription> findTestEffect (const juce::String& subtype)
{
    static std::map<juce::String, juce::PluginDescription> found;
    if (auto it = found.find (subtype); it != found.end()) return it->second;
    const auto bundle = fixtureBundle (subtype == "nbeq" ? "Test EQ" : subtype == "lmtr" ? "Test Limiter" : subtype == "dist" ? "Test Distortion" : "Test Delay");
    juce::VST3PluginFormat format;
    juce::OwnedArray<juce::PluginDescription> types;
    format.findAllTypesForFile (types, bundle.getFullPathName());
    if (types.isEmpty()) return std::nullopt;
    found[subtype] = *types[0];
    return *types[0];
}

juce::File testVst3() { return fixtureBundle ("Test Distortion"); }
#endif
} // namespace

int uiTests (const juce::PluginDescription& effect);   // UiTests.cpp; returns the number of failures

//==============================================================================
int runStateCompat();   // StateCompat.cpp
int runDisplayTests (const juce::PluginDescription& effect);   // DisplayTests.cpp
int runTapTests();      // TapTests.cpp
int runSplitTests (const juce::PluginDescription& effect, const juce::PluginDescription& other);   // SplitTests.cpp
int runScanTests (const juce::File& builtBinary, const juce::File& effect);   // ScanTests.cpp

static int runTests()
{
    juce::ScopedJuceInitialiser_GUI gui;
    engineTests();

    std::cout << "Catalogue\n";
    const auto aus = listAudioUnitEffects();
    const auto delay = findTestEffect ("dely"), dist = findTestEffect ("dist"), limiter = findTestEffect ("lmtr"), eq = findTestEffect ("nbeq");
   #if JUCE_MAC
    check (aus.size() > 5 && delay && dist && limiter && eq, "Audio Unit registry lists Apple's effects (" + juce::String ((int) aus.size()) + " AU effects)");
   #else
    check (aus.empty() && delay && dist && limiter && eq, "no Audio Units here; the test VST3s are listed");
   #endif
    bool selfListed = false;
    {
        juce::SharedResourcePointer<PluginCatalog> catalog;
        for (auto& d : catalog->getEffects()) selfListed |= PluginCatalog::isSelf (d);
    }
    check (! selfListed, "ST Split never offers itself");
    if (! (delay && dist && limiter && eq)) { std::cout << failures << " FAILURES\n"; return 1; }

    // ---- Plug-in browser search
    std::cout << "Plug-in browser\n";
    {
        auto mk = [] (const char* n, const char* m, const char* f)
        {
            juce::PluginDescription d;
            d.name = n; d.manufacturerName = m; d.pluginFormatName = f;
            return d;
        };
        const std::vector<juce::PluginDescription> fx { mk ("Pro Comp 2", "Kestrel", "VST3"), mk ("Pro Tone 3", "Kestrel", "AudioUnit"),
                                                       mk ("Satin 2", "Kestrel", "VST3"), mk ("Drivebox", "Lumen", "AudioUnit"),
                                                       mk ("Levelmate", "Zeta", "VST3") };
        auto names = [] (const std::vector<PluginBrowser::Row>& rows)
        {
            juce::StringArray a;
            for (auto& r : rows) a.add (r.isHeader ? "#" + r.header : r.desc.name);
            return a.joinIntoString ("|");
        };
        check (names (PluginBrowser::buildRows (fx, { fx[3] }, "")) == "#Recent|Drivebox|#Kestrel|Pro Comp 2|Pro Tone 3|Satin 2|#Lumen|Drivebox|#Zeta|Levelmate",
               "empty search: Recent, then grouped by maker");
        check (names (PluginBrowser::buildRows (fx, {}, "pro")) == "Pro Comp 2|Pro Tone 3", "name search");
        check (names (PluginBrowser::buildRows (fx, {}, "kestrel sat")) == "Satin 2", "every word must match (maker + name)");
        check (names (PluginBrowser::buildRows (fx, {}, "AU")) == "Drivebox|Pro Tone 3", "format search (ties sort by name)");
        check (names (PluginBrowser::buildRows (fx, {}, "2")) == "Pro Comp 2|Satin 2", "names whose word starts with the query rank first");
        check (PluginBrowser::buildRows (fx, {}, "zzz").empty(), "no match -> no rows");
    }

    // ---- VST3 scanning happens out of process: a plug-in that crashes while being opened can't take us down.
    std::cout << "Out-of-process VST3 scan\n";
    {
        const auto bundledHelper = PluginCatalog::getScannerFor (juce::File (STSPLIT_BINARY));
        PluginCatalog::setScannerExecutable (bundledHelper);
        check (bundledHelper.existsAsFile(), "scanner helper embedded in the bundle under the name the plug-in looks for");

        juce::AudioPluginFormat* vst3 = nullptr;
        juce::SharedResourcePointer<PluginCatalog> catalog;
        for (auto* f : catalog->getFormatManager().getFormats())
            if (f->getName() == "VST3") vst3 = f;

        auto scan = [&] (const juce::File& bundle, juce::KnownPluginList& list)
        {
            juce::OwnedArray<juce::PluginDescription> found;
            list.scanAndAddFile (bundle.getFullPathName(), false, found, *vst3);
            return (int) found.size();
        };

        const auto stSat = testVst3();
        if (stSat.isDirectory())
        {
            juce::KnownPluginList list;
            list.setCustomScanner (PluginCatalog::makeOutOfProcessScanner());
            check (scan (stSat, list) == 1 && list.getBlacklistedFiles().isEmpty(), "helper lists " + stSat.getFileName());
        }

        // Any other VST3, such as one that crashes a host when it's opened: STSPLIT_SCAN_VST3=<bundle>. Only the helper opens it.
        const auto otherPath = juce::SystemStats::getEnvironmentVariable ("STSPLIT_SCAN_VST3", {});
        const auto otherVst3 = juce::File::isAbsolutePath (otherPath) ? juce::File (otherPath) : juce::File();
        if (otherVst3.isDirectory())
        {
            juce::KnownPluginList list;
            list.setCustomScanner (PluginCatalog::makeOutOfProcessScanner());
            const int n = scan (otherVst3, list);
            check (true, otherVst3.getFileName() + " scanned out of process without affecting this process ("
                         + (n > 0 ? juce::String (n) + " found" : juce::String ("skipped")) + ")");
        }

        // A helper that crashes: the bundle is skipped (blacklisted), nothing else happens.
        {
           #if JUCE_WINDOWS
            auto crasher = juce::File::createTempFile (".cmd");
            crasher.replaceWithText ("@exit -1073741819\r\n");   // what a process that hit an access violation returns
           #else
            auto crasher = juce::File::createTempFile (".sh");
            crasher.replaceWithText ("#!/bin/sh\nkill -SEGV $$\n", false, false, "\n");   // (by default it writes \r\n)
           #endif
            crasher.setExecutePermission (true);
            PluginCatalog::setScannerExecutable (crasher);
            juce::KnownPluginList list;
            list.setCustomScanner (PluginCatalog::makeOutOfProcessScanner());
            const auto anyBundle = stSat.isDirectory() ? stSat : otherVst3;
            if (anyBundle.isDirectory())
                check (scan (anyBundle, list) == 0 && list.getBlacklistedFiles().contains (anyBundle.getFullPathName()),
                       "a crash in the helper skips that bundle");
            crasher.deleteFile();
            PluginCatalog::setScannerExecutable (bundledHelper);
        }

        // A path outside plain ASCII (and the system's code page) reaches the helper intact.
        if (testVst3().isDirectory())
        {
            const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                    .getChildFile (juce::String::fromUTF8 ("ST Split \xe3\x83\x86\xe3\x82\xb9\xe3\x83\x88"));
            const auto copy = folder.getChildFile (testVst3().getFileName());
            check (testVst3().copyDirectoryTo (copy), "test bundle copied to a folder with Japanese characters");
            juce::KnownPluginList list;
            list.setCustomScanner (PluginCatalog::makeOutOfProcessScanner());
            check (scan (copy, list) == 1, "... and scanned there");
            folder.deleteRecursively();
        }

       #if ! JUCE_MAC
        // The whole scan as the plug-in runs it: background thread, one helper per bundle, results in the list.
        {
            PluginCatalog::setSearchPath (juce::FileSearchPath (STSPLIT_FIXTURES));
            catalog->rescanAll();
            for (int i = 0; i < 600 && catalog->isScanning(); ++i) juce::Thread::sleep (50);
            juce::StringArray names;
            for (auto& d : catalog->getEffects()) names.add (d.name);
            check (! catalog->isScanning() && names.joinIntoString (",") == "Test Delay,Test Distortion,Test EQ,Test Limiter",
                   "background scan lists every VST3 in the folder (" + names.joinIntoString (", ") + ")");
        }
       #endif
    }

    std::cout << "Hosting\n";
    auto proc = std::make_unique<StSplitProcessor>();
    auto& p = *proc;
    auto& chains = p.getChains();
    p.setPlayConfigDetails (2, 2, 48000.0, 512);
    p.prepareToPlay (48000.0, 512);

    const auto eqUid = chains.addPlugin (0, 0, *eq);
    const auto limUid = chains.addPlugin (0, 1, *limiter);
    const auto distUid = chains.addPlugin (1, 0, *dist);
    check (chains.getNumSlots (0) == 2 && chains.getNumSlots (1) == 1, "plug-ins added to both bands");
    check (chains.getInstance (eqUid) != nullptr && chains.getInstance (limUid) != nullptr && chains.getInstance (distUid) != nullptr,
           "hosted plug-ins instantiated");
    const int limLatency = chains.getInstance (limUid) != nullptr ? chains.getInstance (limUid)->getLatencySamples() : -1;
    check (chains.getBandLatency (0) == limLatency && p.getLatencySamples() == chains.getTotalLatency(),
           "band latency = sum of its plug-ins, reported to the host (" + juce::String (limLatency) + " samples)");

    bool finite = true;
    float peak = runNoise (p, 40, 512, finite);
    check (finite && peak > 0.01f && peak < 16.0f, "hosted chains process (peak " + juce::String (peak, 3) + ")");

    // Move: the same instance keeps running in the other band.
    auto* eqInstance = chains.getInstance (eqUid);
    chains.moveSlot (eqUid, 1, 0);
    check (chains.findBand (eqUid) == 1 && chains.getInstance (eqUid) == eqInstance && chains.getSlots (1)[0].uid == eqUid,
           "move to the other band keeps the instance");
    chains.moveSlot (distUid, 1, 0);
    check (chains.getSlots (1)[0].uid == distUid, "reorder within a band");

    chains.setSlotBypassed (limUid, true);
    check (chains.getSlots (0)[0].bypassed && chains.getBandLatency (0) == 0, "bypassed slot leaves the chain (and its latency)");
    chains.setSlotBypassed (limUid, false);

    // Remove + undo: the plug-in comes back with its settings.
    auto* distInst = chains.getInstance (distUid);
    auto* distParam = distInst != nullptr && ! distInst->getParameters().isEmpty() ? distInst->getParameters()[0] : nullptr;
    if (distParam != nullptr) distParam->setValue (0.37f);
    chains.removeSlot (distUid);
    check (chains.getNumSlots (1) == 1 && chains.getInstance (distUid) == nullptr, "remove");
    p.undoManager.undo();
    chains.handlePendingChanges();
    auto* restored = chains.getInstance (distUid);
    check (restored != nullptr && chains.findBand (distUid) == 1, "undo brings the plug-in back");
    if (restored != nullptr && distParam != nullptr)
        check (std::abs (restored->getParameters()[0]->getValue() - 0.37f) < 1.0e-3f, "... with its settings");
    p.undoManager.redo();
    chains.handlePendingChanges();
    check (chains.getInstance (distUid) == nullptr, "redo removes it again");
    p.undoManager.undo();
    chains.handlePendingChanges();

    // Replace keeps the position.
    chains.replacePlugin (limUid, *delay);
    const auto band0 = chains.getSlots (0);
    check (band0.size() == 1 && band0[0].name == delay->name, "replace keeps the slot position");
    const auto delayUid = band0.empty() ? juce::String() : band0[0].uid;

    // ---- State round trip (session save / restore)
    if (auto* d = chains.getInstance (delayUid))
        if (! d->getParameters().isEmpty()) d->getParameters()[0]->setValue (0.61f);
    setParam (p, ids::crossover (0), 1234.0f);
    juce::MemoryBlock state;
    p.getStateInformation (state);

    {
        StSplitProcessor p2;
        p2.setPlayConfigDetails (2, 2, 48000.0, 512);
        p2.prepareToPlay (48000.0, 512);
        p2.setStateInformation (state.getData(), (int) state.getSize());
        p2.getChains().handlePendingChanges();
        const auto s0 = p2.getChains().getSlots (0), s1 = p2.getChains().getSlots (1);
        check (s0.size() == 1 && s1.size() == 2 && s0[0].name == delay->name && s1[0].name == dist->name && s1[1].name == eq->name,
               "session restore rebuilds both chains in order");
        auto* d2 = s0.empty() ? nullptr : p2.getChains().getInstance (s0[0].uid);
        check (d2 != nullptr && ! d2->getParameters().isEmpty() && std::abs (d2->getParameters()[0]->getValue() - 0.61f) < 1.0e-3f,
               "... with each plug-in's settings");
        check (std::abs (p2.getCrossover (0) - 1234.0f) < 1.0f, "... and the split frequency");
        bool f2 = true;
        runNoise (p2, 10, 512, f2);
        check (f2, "restored session processes");
    }

    // ---- A/B: B starts as a copy; emptying it and switching back restores A's chain.
    p.ab.select (1);
    chains.handlePendingChanges();
    for (auto& s : chains.getSlots (1)) chains.removeSlot (s.uid);
    check (chains.getNumSlots (1) == 0, "B: high band emptied");
    p.ab.select (0);
    chains.handlePendingChanges();
    check (chains.getNumSlots (1) == 2, "A: high band chain back");

    // ---- Odd block sizes with hosted plug-ins
    for (int bs : { 1, 7, 63, 64, 65, 333, 2048 })
    {
        p.prepareToPlay (44100.0, bs);
        const float pk = runNoise (p, 8, bs, finite);
        check (finite && pk < 16.0f, "block size " + juce::String (bs));
    }

    // ---- Solo
    p.prepareToPlay (48000.0, 512);
    setParam (p, ids::band (0, "solo"), 1.0f);
    setParam (p, ids::band (0, "mute"), 1.0f);
    {
        bool f = true;
        runNoise (p, 4, 512, f);
        const float pk = runNoise (p, 4, 512, f);
        check (pk < 1.0e-4f, "solo low + mute low -> silence");
    }
    setParam (p, ids::band (0, "solo"), 0.0f);
    setParam (p, ids::band (0, "mute"), 0.0f);

    // ---- double-click types, Cmd-click resets, on every control that holds a number
    {
        std::unique_ptr<juce::AudioProcessorEditor> gestureEditor (p.createEditor());
        gestureEditor->setSize (StSplitEditor::designWidth, StSplitEditor::designHeight);
        const int tried = st::testing::checkGestures (*gestureEditor, [] (bool ok, const juce::String& what) { if (! ok) check (false, what); });
        check (tried > 4, "gestures: " + juce::String (tried) + " knobs and values type on double-click and reset on Cmd-click");
    }

    // ---- Editor: plug-in windows open and close with their slot.
    {
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        ed->setSize (StSplitEditor::designWidth, StSplitEditor::designHeight);
        auto* e = dynamic_cast<StSplitEditor*> (ed.get());
        const auto uid = chains.getSlots (1)[0].uid;
        e->openPluginWindow (uid);
        check (e->getNumOpenPluginWindows() == 1, "plug-in window opens");
        chains.removeSlot (uid);
        check (e->getNumOpenPluginWindows() == 0, "removing the slot closes its window first");
        juce::Image img (juce::Image::ARGB, ed->getWidth(), ed->getHeight(), true);
        juce::Graphics g (img);
        ed->paintEntireComponent (g, true);
    }

    // ---- VST3 hosting (only that bundle is opened).
    {
        const auto bundle = testVst3();
        const auto vst3Name = bundle.getFileNameWithoutExtension();
        if (bundle.isDirectory())
        {
            juce::OwnedArray<juce::PluginDescription> found;
            for (auto* f : chains.getCatalog().getFormatManager().getFormats())
                if (f->getName() == "VST3") f->findAllTypesForFile (found, bundle.getFullPathName());
            check (found.size() == 1, "VST3 description read from " + bundle.getFileName());
            if (! found.isEmpty())
            {
                const auto uid = chains.addPlugin (0, 0, *found[0]);
                auto* inst = chains.getInstance (uid);
                check (inst != nullptr && inst->getName() == vst3Name, vst3Name + " VST3 hosted in the low band");
                bool f = true;
                const float pk = runNoise (p, 20, 512, f);
                check (f && pk > 0.01f && pk < 16.0f, "VST3 chain processes (peak " + juce::String (pk, 3) + ")");
                if (inst != nullptr) inst->getParameters()[1]->setValue (0.8f);
                juce::MemoryBlock st;
                p.getStateInformation (st);
                StSplitProcessor p3;
                p3.setPlayConfigDetails (2, 2, 48000.0, 512);
                p3.prepareToPlay (48000.0, 512);
                p3.setStateInformation (st.getData(), (int) st.getSize());
                p3.getChains().handlePendingChanges();
                auto* inst3 = p3.getChains().getInstance (uid);
                check (inst3 != nullptr && std::abs (inst3->getParameters()[1]->getValue() - 0.8f) < 1.0e-3f,
                       "VST3 state restored in a new session");
                chains.removeSlot (uid);
            }
        }
        else
            std::cout << "  (skipped VST3 test: ~/Library/Audio/Plug-Ins/VST3/ST Sat.vst3 not installed)\n";
    }

    // ---- Preset load replaces the chain
    p.presets.loadPreset (0);
    chains.handlePendingChanges();
    check (chains.getNumSlots (0) == 0 && chains.getNumSlots (1) == 0, "Init preset clears the chains");

    // ---- CPU
    {
        chains.addPlugin (0, 0, *eq);
        chains.addPlugin (0, 1, *limiter);
        chains.addPlugin (1, 0, *dist);
        chains.addPlugin (1, 1, *eq);
        const int blocks = 400;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        runNoise (p, blocks, 512, finite);
        const auto ms = juce::Time::getMillisecondCounterHiRes() - t0;
        std::cout << "  CPU (4 hosted plug-ins): " << juce::String (100.0 * ms / (blocks * 512 / 48.0), 1) << "% of one core\n";
    }

    proc.reset();
    failures += uiTests (*delay);
    failures += runSplitTests (*delay, *limiter);
    failures += runTapTests();
    failures += runDisplayTests (*delay);
    failures += runStateCompat();
    failures += runScanTests (juce::File (STSPLIT_BINARY), testVst3());   // last: it changes where the scanner looks
    std::cout << (failures == 0 ? "ALL PASSED" : juce::String (failures) + " FAILURES") << "\n";
    return failures == 0 ? 0 : 1;
}

//==============================================================================
namespace
{
/** Renders the editor after letting its timers run for a while (needs a running message loop). */
struct Snapshotter : juce::Timer
{
    struct Job { std::function<void()> setup; juce::String name; float scale = 1.0f; std::function<void (StSplitEditor&)> afterOpen; };
    StSplitProcessor& p;
    juce::File dir;
    std::vector<Job> jobs;
    size_t index = 0;
    int ticks = 0;
    bool opened = false;
    std::unique_ptr<juce::AudioProcessorEditor> ed;

    Snapshotter (StSplitProcessor& proc, juce::File d) : p (proc), dir (d) {}

    void timerCallback() override
    {
        if (ed == nullptr)
        {
            if (index >= jobs.size()) { stopTimer(); juce::JUCEApplicationBase::quit(); return; }
            if (jobs[index].setup) jobs[index].setup();
            p.getChains().handlePendingChanges();
            ed.reset (p.createEditor());
            ed->setSize (juce::roundToInt ((float) StSplitEditor::designWidth * jobs[index].scale),
                         juce::roundToInt ((float) StSplitEditor::designHeight * jobs[index].scale));
            ticks = 0;
            opened = false;
        }

        bool f = true;
        runNoise (p, 4, 256, f);

        if (! opened && ticks > 6 && jobs[index].afterOpen)
        {
            if (auto* e = dynamic_cast<StSplitEditor*> (ed.get())) jobs[index].afterOpen (*e);
            opened = true;
        }

        if (++ticks > 50)
        {
            auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
            auto file = dir.getChildFile (jobs[index].name + ".png");
            file.deleteFile();
            juce::FileOutputStream out (file);
            juce::PNGImageFormat().writeImageToStream (img, out);
            std::cout << "wrote " << file.getFullPathName() << "\n";
            ed.reset();
            ++index;
        }
    }
};
}

static juce::File snapshotDir;

struct SnapshotApp : juce::JUCEApplicationBase
{
    std::unique_ptr<StSplitProcessor> proc;
    std::unique_ptr<Snapshotter> snap;

    const juce::String getApplicationName() override { return "StSplitSnapshots"; }
    const juce::String getApplicationVersion() override { return "1"; }
    bool moreThanOneInstanceAllowed() override { return true; }
    void anotherInstanceStarted (const juce::String&) override {}
    void suspended() override {}
    void resumed() override {}
    void systemRequestedQuit() override { quit(); }
    void unhandledException (const std::exception*, const juce::String&, int) override {}
    void shutdown() override { snap.reset(); proc.reset(); }

    void initialise (const juce::String&) override
    {
        proc = std::make_unique<StSplitProcessor>();
        auto& p = *proc;
        p.setPlayConfigDetails (2, 2, 48000.0, 512);
        p.prepareToPlay (48000.0, 512);
        snapshotDir.createDirectory();
       #if ! JUCE_MAC
        PluginCatalog::setScannerExecutable (PluginCatalog::getScannerFor (juce::File (STSPLIT_BINARY)));
        PluginCatalog::setSearchPath (juce::FileSearchPath (STSPLIT_FIXTURES));
        p.getChains().getCatalog().refresh();
       #endif

        snap = std::make_unique<Snapshotter> (p, snapshotDir);
        snap->jobs.push_back ({ [&p] { p.presets.loadPreset (0); }, "01_empty" });
        snap->jobs.push_back ({ [&p]
        {
            p.presets.loadPreset (0);
            p.getChains().handlePendingChanges();
            auto& c = p.getChains();
            if (auto d = findTestEffect ("nbeq")) c.addPlugin (0, 0, *d);
            if (auto d = findTestEffect ("lmtr")) c.addPlugin (0, 1, *d);
            if (auto d = findTestEffect ("dist")) c.addPlugin (1, 0, *d);
            if (auto d = findTestEffect ("dely"))
            {
                const auto uid = c.addPlugin (1, 1, *d);
                c.setSlotBypassed (uid, true);
            }
            auto missing = *findTestEffect ("dely");
            missing.name = "Vintage Comp";
            missing.manufacturerName = "Nowhere Audio";
            missing.fileOrIdentifier = "AudioUnit:Effects/aufx,zzzz,Nowh";
            c.addPlugin (1, 2, missing);
            auto& x = p.param (ids::crossover (0));
            x.setValueNotifyingHost (x.convertTo0to1 (320.0f));
            p.uiState.setProperty ("selectedBand", 1, nullptr);
        }, "02_chains" });
        snap->jobs.push_back ({ [&p] { p.uiState.setProperty ("selectedBand", 0, nullptr); }, "03_small_scale", 0.75f });
        snap->jobs.push_back ({ [&p]
        {
            auto& s = p.bandParam (0, "solo");
            s.setValueNotifyingHost (1.0f);
            auto& l = p.bandParam (1, "level");
            l.setValueNotifyingHost (l.convertTo0to1 (-9.0f));
        }, "04_solo_low" });
        snap->jobs.push_back ({ [&p]
        {
            p.bandParam (0, "solo").setValueNotifyingHost (0.0f);
            p.uiState.setProperty ("selectedBand", 1, nullptr);
        }, "05_plugin_browser", 1.0f, [] (StSplitEditor& e)
        {
            e.getStack (1).showAddMenu (3, nullptr);
            if (auto* b = PluginBrowser::getOpen()) b->setQuery (PluginCatalog::hasAudioUnits ? "AU" : "VST3");
        } });
        snap->jobs.push_back ({ [&p] { p.param (ids::slope).setValueNotifyingHost (1.0f); }, "06_slope_48" });
        // several splits: three bands, the pointer in the strip that adds one, six bands, and splits as close as they go
        auto setHz = [&p] (int i, float hz) { auto& x = p.param (ids::crossover (i)); x.setValueNotifyingHost (x.convertTo0to1 (hz)); };
        snap->jobs.push_back ({ [&p, setHz]
        {
            p.presets.loadPreset (0);
            p.getChains().handlePendingChanges();
            setHz (0, 180.0f);
            p.addSplit (2600.0f);
            auto& c = p.getChains();
            if (auto d = findTestEffect ("nbeq")) c.addPlugin (0, 0, *d);
            if (auto d = findTestEffect ("dist")) c.addPlugin (1, 0, *d);
            if (auto d = findTestEffect ("lmtr")) c.addPlugin (1, 1, *d);
            if (auto d = findTestEffect ("dely")) c.addPlugin (2, 0, *d);
            p.uiState.setProperty ("selectedBand", 1, nullptr);
        }, "07_three_bands" });
        snap->jobs.push_back ({ {}, "08_add_split", 1.0f, [] (StSplitEditor& e)
        {
            auto& d = e.getDisplay();
            d.mouseMove (st::testing::mouseEvent (d, { 560.0f, SplitDisplay::headerY + 34.0f }));
        } });
        snap->jobs.push_back ({ [&p] { p.addSplit (70.0f); p.addSplit (700.0f); p.addSplit (8000.0f); p.uiState.setProperty ("selectedBand", 3, nullptr); }, "09_six_bands" });
        snap->jobs.push_back ({ [setHz] { float hz = 300.0f; for (int i = 0; i < kMaxCrossovers; ++i, hz *= 1.3f) setHz (i, hz); }, "10_close_splits" });
        snap->startTimerHz (60);
    }
};

static juce::JUCEApplicationBase* createSnapshotApp() { return new SnapshotApp(); }

int runVideoRender (int argc, char** argv);   // VideoRender.cpp

int main (int argc, char** argv)
{
    juce::StringArray args (argv + 1, argc - 1);
    if (args.contains ("--load"))
    {
        // processor time while it plays, as a DAW's meter shows it (options: st_load.h)
        juce::ScopedJuceInitialiser_GUI gui;
        StSplitProcessor p;
        auto add = [&p] (int band, int index, const char* effect) { if (auto d = findTestEffect (effect)) p.getChains().addPlugin (band, index, *d); };
        return st::runLoadTool (p, args, {
            { "chains", [&] { add (0, 0, "nbeq"); add (0, 1, "lmtr"); add (1, 0, "dist"); add (1, 1, "dely"); p.getChains().handlePendingChanges(); } },
            { "browser", [&p]   // once the window is there
              {
                  juce::Timer::callAfterDelay (400, [&p] { if (auto* e = dynamic_cast<StSplitEditor*> (p.getActiveEditor())) e->getStack (1).showAddMenu (0, nullptr); });
              } } });
    }
    if (args.contains ("--video"))
        return runVideoRender (argc, argv);
    if (args.contains ("--state-compat") || args.contains ("--taps"))
    {
        juce::ScopedJuceInitialiser_GUI gui;
        return (args.contains ("--state-compat") ? runStateCompat() : runTapTests()) == 0 ? 0 : 1;
    }
    if (args.contains ("--display"))
    {
        juce::ScopedJuceInitialiser_GUI gui;
        const auto delay = findTestEffect ("dely");
        return delay && runDisplayTests (*delay) == 0 ? 0 : 1;
    }
    if (args.contains ("--scan"))
    {
        juce::ScopedJuceInitialiser_GUI gui;
        return runScanTests (juce::File (STSPLIT_BINARY), testVst3()) == 0 ? 0 : 1;
    }
    if (args.contains ("--splits"))
    {
        juce::ScopedJuceInitialiser_GUI gui;
        const auto delay = findTestEffect ("dely"), limiter = findTestEffect ("lmtr");
        return delay && limiter && runSplitTests (*delay, *limiter) == 0 ? 0 : 1;
    }
    if (args.contains ("--snapshot"))
    {
        snapshotDir = juce::File (args[args.indexOf ("--snapshot") + 1]);
        juce::JUCEApplicationBase::createInstance = &createSnapshotApp;
        return st::runTestApp (argc, argv);
    }
    return runTests();
}
