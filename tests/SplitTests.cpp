// More than one split: the engine with 2..6 bands, adding and removing splits (parameters, plug-ins, undo, sessions), and
// the display's way of doing it.
//   StSplitPluginTests --splits
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "host/PluginCloser.h"
#include <st_shell/testing/st_test_app.h>
#if JUCE_MAC
 #include <AudioToolbox/AudioUnitUtilities.h>
#endif
#include <st_shell/testing/st_gestures.h>
#include <st_shell/testing/st_cards.h>
#include "ui/Strip.h"

using namespace stsplit;

int runSplitTests (const juce::PluginDescription& effect, const juce::PluginDescription& other);

namespace
{
int failures = 0;
void check (bool ok, const juce::String& what)
{
    std::cout << (ok ? "  ok   " : "  FAIL ") << what << "\n";
    if (! ok) ++failures;
}

constexpr float someSplits[kMaxCrossovers] = { 90.0f, 300.0f, 1100.0f, 3500.0f, 9000.0f };

EngineSettings settingsFor (int numBands)
{
    EngineSettings s;
    s.numBands = numBands;
    for (int i = 0; i < kMaxCrossovers; ++i) s.crossovers[(size_t) i] = someSplits[i];
    return s;
}

/** Delays one band (and says so), and can leave a constant in another one's place. */
struct DelayedBand : BandProcessor
{
    int band = 0, delay = 0;
    st::dsp::DelayLine line;
    DelayedBand (int b, int d) : band (b), delay (d) { line.prepare (2, 9600); line.setDelay (d); }
    int getBandLatency (int b) const noexcept override { return b == band ? delay : 0; }
    bool processBand (int b, juce::AudioBuffer<float>& buf, int n) noexcept override { if (b == band) line.process (buf, n); return true; }
};

/** Plays a signal; `before` is called ahead of every block with the position in samples. */
std::vector<float> play (Engine& e, BandProcessor* chains, int total, int block, const std::function<float (int)>& signal, const std::function<void (int)>& before = {})
{
    juce::AudioBuffer<float> buf (2, block);
    std::vector<float> out;
    out.reserve ((size_t) total);
    for (int start = 0; start < total; start += block)
    {
        if (before) before (start);
        for (int i = 0; i < block; ++i)
            for (int c = 0; c < 2; ++c) buf.setSample (c, i, signal (start + i));
        e.process (buf, block, chains);
        for (int i = 0; i < block; ++i) out.push_back (buf.getSample (0, i));
    }
    return out;
}

float noiseAt (int i)   // the same for the same position
{
    auto x = (juce::uint32) i * 2654435761u;
    x ^= x >> 15; x *= 2246822519u; x ^= x >> 13;
    return 0.5f * ((float) (x & 0xffff) / 32768.0f - 1.0f);
}

void testEngine()
{
    std::cout << "Several splits: engine\n";
    for (int bands = 2; bands <= kMaxBands; ++bands)
    {
        float worst = 0.0f;
        for (int slope = 0; slope < 3; ++slope)
        {
            Engine e;
            e.prepare (48000.0, 512, 1, 480);
            auto s = settingsFor (bands);
            s.slope = (st::dsp::Crossover::Slope) slope;
            e.setSettings (s);
            e.reset();
            constexpr int order = 14, size = 1 << order;
            const auto ir = play (e, nullptr, size, 512, [] (int i) { return i == 0 ? 1.0f : 0.0f; });
            juce::dsp::FFT fft (order);
            std::vector<float> data ((size_t) size * 2, 0.0f);
            std::copy (ir.begin(), ir.end(), data.begin());
            fft.performFrequencyOnlyForwardTransform (data.data());
            for (int k = 1; k < size / 2; ++k) worst = juce::jmax (worst, std::abs (juce::Decibels::gainToDecibels (data[(size_t) k], -200.0f)));
        }
        check (worst < 0.05f, juce::String (bands) + " bands sum flat at every slope (max dev " + juce::String (worst, 4) + " dB)");

        float err = 0.0f;
        for (int delayed = 0; delayed < bands; ++delayed)
        {
            auto s = settingsFor (bands);
            for (auto& b : s.bands) b.mix = 0.5f;
            Engine ref, test;
            for (auto* e : { &ref, &test }) { e->prepare (48000.0, 256, 2, 4800); e->setSettings (s); e->reset(); }
            DelayedBand chains (delayed, 137);
            const auto a = play (ref, nullptr, 9600, 256, noiseAt), b = play (test, &chains, 9600, 256, noiseAt);
            for (size_t i = 137; i < b.size(); ++i) err = juce::jmax (err, std::abs (b[i] - a[i - 137]));
        }
        check (err < 1.0e-4f, juce::String (bands) + " bands: a latency in any of them leaves all aligned, partial mix too (max err " + juce::String (err, 7) + ")");
    }

    // Another number of bands while a low tone plays: no step in the output that the tone doesn't have itself.
    const auto tone = [] (int i) { return 0.5f * std::sin ((float) i * juce::MathConstants<float>::twoPi * 60.0f / 48000.0f); };
    const float steepest = 0.5f * juce::MathConstants<float>::twoPi * 60.0f / 48000.0f;
    for (int block : { 64, 100, 512 })
    {
        Engine e;
        e.prepare (48000.0, block, 2, 4800);
        e.setSettings (settingsFor (2));
        e.reset();
        const auto out = play (e, nullptr, block * (48000 / block), block, tone, [&] (int at)
        {
            const int step = at / (block * juce::jmax (1, 6000 / block));
            static constexpr int counts[] = { 2, 3, 6, 5, 2, 4, 4, 3, 2 };
            e.setSettings (settingsFor (counts[juce::jmin (step, 8)]));
        });
        float jump = 0.0f, late = 0.0f;
        for (size_t i = 1; i < out.size(); ++i) jump = juce::jmax (jump, std::abs (out[i] - out[i - 1]));
        for (size_t i = out.size() - 1600; i < out.size(); ++i) late = juce::jmax (late, std::abs (out[i]));
        // the fades (5 ms) themselves are as steep as 0.5 / 240 per sample
        check (jump < steepest + 0.5f / 240.0f + 1.0e-3f, "blocks of " + juce::String (block) + ": no clicks when bands come and go (largest step " + juce::String (jump, 5) + ")");
        check (std::abs (late - 0.5f) < 0.01f, "... and the tone is back in full (" + juce::String (late, 3) + ")");
    }

    // A band that comes back into use has nothing of what it played earlier.
    {
        Engine e;
        e.prepare (48000.0, 256, 2, 4800);
        e.setSettings (settingsFor (3));
        e.reset();
        DelayedBand chains (0, 4000);   // the others wait for it in their delay lines
        play (e, &chains, 25600, 256, noiseAt);
        e.setSettings (settingsFor (2));
        play (e, &chains, 25600, 256, [] (int) { return 0.0f; });
        e.setSettings (settingsFor (3));
        const auto out = play (e, &chains, 25600, 256, [] (int) { return 0.0f; });
        float peak = 0.0f;
        for (auto v : out) peak = juce::jmax (peak, std::abs (v));
        check (peak < 1.0e-5f, "a band that comes back doesn't play old sound (" + juce::String (peak, 7) + ")");
    }
}

//==============================================================================
juce::String splitsOf (StSplitProcessor& p)
{
    juce::StringArray a;
    for (int i = 0; i < p.getNumSplits(); ++i) a.add (juce::String (juce::roundToInt (p.getCrossover (i))));
    return a.joinIntoString (" ");
}

/** The slots' uids per band: "ab|c||". */
juce::String chainsOf (StSplitProcessor& p, const juce::StringArray& uids)
{
    juce::StringArray a;
    for (int b = 0; b < p.getNumBands(); ++b)
    {
        juce::String s;
        for (auto& slot : p.getChains().getSlots (b)) s << juce::String::charToString ((juce::juce_wchar) ('a' + uids.indexOf (slot.uid)));
        a.add (s);
    }
    return a.joinIntoString ("|");
}

void setBand (StSplitProcessor& p, int band, const char* suffix, float plain)
{
    auto& q = p.bandParam (band, suffix);
    q.setValueNotifyingHost (q.convertTo0to1 (plain));
}
float bandValue (StSplitProcessor& p, int band, const char* suffix) { auto& q = p.bandParam (band, suffix); return q.convertFrom0to1 (q.getValue()); }

void undo (StSplitProcessor& p) { p.undoLastStep(); p.getChains().handlePendingChanges(); st::pumpMessages (0.02); }
void redo (StSplitProcessor& p) { p.undoManager.redo(); p.getChains().handlePendingChanges(); st::pumpMessages (0.02); }

float playNoise (StSplitProcessor& p, int blocks)
{
    juce::AudioBuffer<float> buf (2, 512);
    juce::MidiBuffer midi;
    float peak = 0.0f;
    for (int k = 0; k < blocks; ++k)
    {
        for (int i = 0; i < 512; ++i) for (int c = 0; c < 2; ++c) buf.setSample (c, i, noiseAt (k * 512 + i));
        p.processBlock (buf, midi);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < 512; ++i) { const float v = buf.getSample (c, i); peak = std::isfinite (v) ? juce::jmax (peak, std::abs (v)) : 1.0e9f; }
    }
    return peak;
}

void testProcessor (const juce::PluginDescription& effect, const juce::PluginDescription& other)
{
    std::cout << "Several splits: parameters and plug-ins\n";
    StSplitProcessor p;
    auto& chains = p.getChains();
    p.setPlayConfigDetails (2, 2, 48000.0, 512);
    p.prepareToPlay (48000.0, 512);
    check (p.getNumBands() == 2 && splitsOf (p) == "400", "a new instance has one split at 400 Hz");

    juce::StringArray uids;
    uids.add (chains.addPlugin (0, 0, effect));
    uids.add (chains.addPlugin (1, 0, other));
    uids.add (chains.addPlugin (1, 1, effect));
    setBand (p, 0, "level", -3.0f);
    setBand (p, 1, "level", 4.0f);
    setBand (p, 1, "mix", 60.0f);
    auto* instance = chains.getInstance (uids[1]);
    auto* prm = instance->getParameters()[0];
    prm->setValue (0.37f);
    check (chainsOf (p, uids) == "a|bc", "plug-ins in both bands");

    // ---- divide the top band: the part below keeps the plug-ins
    check (p.addSplit (3000.0f) == 2 && p.getNumBands() == 3 && splitsOf (p) == "400 3000", "a split at 3 kHz divides the high band (" + splitsOf (p) + ")");
    check (chainsOf (p, uids) == "a|bc|", "its plug-ins stay below the new split, the new band has none (" + chainsOf (p, uids) + ")");
    check (std::abs (bandValue (p, 2, "level") - 4.0f) < 0.01f && std::abs (bandValue (p, 2, "mix") - 60.0f) < 0.01f, "the new band has the settings of the one it comes from");
    check (p.bandParam (1, "level").getName (64) == "Mid Level" && p.bandParam (2, "level").getName (64) == "High Level" && p.bandParam (3, "level").getName (64) == "Band 4 Level",
           "the host's parameter names follow");

    // ---- divide the bottom band: everything above moves up and keeps running
    check (p.addSplit (100.0f) == 1 && splitsOf (p) == "100 400 3000", "a split at 100 Hz divides the low band (" + splitsOf (p) + ")");
    check (chainsOf (p, uids) == "a||bc|" && chains.getInstance (uids[1]) == instance, "the chains above move up, the same instances keep running (" + chainsOf (p, uids) + ")");
    check (std::abs (bandValue (p, 0, "level") + 3.0f) < 0.01f && std::abs (bandValue (p, 1, "level") + 3.0f) < 0.01f && std::abs (bandValue (p, 2, "level") - 4.0f) < 0.01f
               && std::abs (bandValue (p, 2, "mix") - 60.0f) < 0.01f, "... with their bands' settings");
    const float peak = playNoise (p, 20);
    check (peak > 0.01f && peak < 16.0f, "four bands with hosted plug-ins process (peak " + juce::String (peak, 3) + ")");
    check (p.getLatencySamples() == chains.getTotalLatency(), "latency reported");

    // ---- undo and redo, one step each
    undo (p);
    check (splitsOf (p) == "400 3000" && chainsOf (p, uids) == "a|bc|" && std::abs (bandValue (p, 1, "level") - 4.0f) < 0.01f, "one undo takes the last split back (" + splitsOf (p) + ", " + chainsOf (p, uids) + ")");
    undo (p);
    check (splitsOf (p) == "400" && chainsOf (p, uids) == "a|bc" && chains.getInstance (uids[1]) == instance, "another one the first (" + splitsOf (p) + ", " + chainsOf (p, uids) + ")");
    check (p.bandParam (1, "level").getName (64) == "High Level", "... and the names are back");
    redo (p);
    redo (p);
    check (splitsOf (p) == "100 400 3000" && chainsOf (p, uids) == "a||bc|" && chains.getInstance (uids[1]) == instance, "redo both (" + splitsOf (p) + ", " + chainsOf (p, uids) + ")");

    // ---- a session with four bands
    {
        juce::MemoryBlock state;
        p.getStateInformation (state);
        StSplitProcessor q;
        q.setPlayConfigDetails (2, 2, 48000.0, 512);
        q.prepareToPlay (48000.0, 512);
        q.setStateInformation (state.getData(), (int) state.getSize());
        q.getChains().handlePendingChanges();
        st::pumpMessages (0.02);
        auto* there = q.getChains().getInstance (uids[1]);
        check (splitsOf (q) == "100 400 3000" && chainsOf (q, uids) == "a||bc|" && there != nullptr && std::abs (there->getParameters()[0]->getValue() - 0.37f) < 1.0e-3f,
               "a session keeps splits, chains and plug-in settings (" + splitsOf (q) + ", " + chainsOf (q, uids) + ")");
        check (q.bandParam (3, "mix").getName (64) == "High Mix", "... and names");
        q.presets.loadPreset (0);
        q.getChains().handlePendingChanges();
        check (q.getNumBands() == 2 && splitsOf (q) == "400" && chainsOf (q, uids) == "|", "Init goes back to one split");
    }

    // ---- A/B: B with one split less
    p.ab.select (1);
    chains.handlePendingChanges();
    p.removeSplit (0, 0);
    check (splitsOf (p) == "400 3000" && chainsOf (p, uids) == "a|bc|", "B: one split less");
    p.ab.select (0);
    chains.handlePendingChanges();
    check (splitsOf (p) == "100 400 3000" && chainsOf (p, uids) == "a||bc|", "A has all of them");

    // ---- remove: the band that is kept takes over the range of the other
    p.removeSplit (1, 2);
    check (splitsOf (p) == "100 3000" && chainsOf (p, uids) == "a|bc|" && std::abs (bandValue (p, 1, "level") - 4.0f) < 0.01f, "remove a split, keep the band above it (" + splitsOf (p) + ", " + chainsOf (p, uids) + ")");
    check (std::abs (p.bandParam (3, "level").getValue() - p.bandParam (3, "level").getDefaultValue()) < 1.0e-6f, "what is no longer in use is at its defaults");
    const int before = chains.getNumSlots (1);
    p.removeSplit (0, 0);
    check (before == 2 && splitsOf (p) == "3000" && chainsOf (p, uids) == "a|" && chains.getInstance (uids[1]) == nullptr, "remove a split, keep the band below: the other goes with its plug-ins (" + chainsOf (p, uids) + ")");
    p.removeSplit (0, 0);
    check (p.getNumBands() == 2, "the last split stays");
    undo (p);
    auto* back = chains.getInstance (uids[1]);
    check (splitsOf (p) == "100 3000" && chainsOf (p, uids) == "a|bc|" && back != nullptr && std::abs (back->getParameters()[0]->getValue() - 0.37f) < 1.0e-3f,
           "undo brings the band back, with its plug-ins and their settings");

    // ---- limits
    while (p.addSplit (p.getNewSplitRange (p.getNumBands() - 1).getStart() * 1.6f) > 0) {}
    check (p.getNumBands() == kMaxBands && p.addSplit (50.0f) == -1, "up to " + juce::String (kMaxBands) + " bands (" + splitsOf (p) + ")");
    p.removeSplit (4, 4);
    p.setCrossover (1, 104.0f, true);
    check (std::abs (p.getCrossover (1) - 118.0f) < 0.5f && p.getNewSplitRange (1).isEmpty() && p.addSplit (110.0f) == -1, "splits keep a distance, and there is no room for one between two that close");
    check (p.addSplit (5.0f) == 1 && std::abs (p.getCrossover (0) - 25.0f) < 0.1f, "a split outside the range goes to its end (" + splitsOf (p) + ")");

    // ---- the count set by a host: what is not in use is kept
    {
        StSplitProcessor q;
        auto& n = q.param (ids::numBands);
        check (! n.isAutomatable(), "the number of bands is nothing to automate");
        n.setValueNotifyingHost (n.convertTo0to1 (3.0f));
        st::pumpMessages (0.03);
        const auto uid = q.getChains().addPlugin (2, 0, effect);
        check (uid.isNotEmpty() && q.getChains().getInstance (uid) != nullptr, "three bands set by the host");
        n.setValueNotifyingHost (n.convertTo0to1 (2.0f));
        st::pumpMessages (0.03);
        check (q.getChains().getInstance (uid) == nullptr && ! q.getChains().canAdd (2), "back to two: the third band's plug-in doesn't run");
        n.setValueNotifyingHost (n.convertTo0to1 (3.0f));
        st::pumpMessages (0.03);
        check (q.getChains().getInstance (uid) != nullptr, "... and is there again with three");
        auto& x1 = q.param (ids::crossover (0));
        x1.setValueNotifyingHost (x1.convertTo0to1 (5000.0f));   // above split 2, which is at 1.5 kHz
        check (q.getCrossover (1) > q.getCrossover (0), "splits stay in order whatever a host sets");
    }

    // ---- adding and removing while audio runs on another thread
    {
        std::atomic<bool> stop { false };
        std::atomic<int> played { 0 };
        std::atomic<float> loudest { 0.0f };
        std::thread audio ([&] { while (! stop) { loudest = juce::jmax (loudest.load(), playNoise (p, 4)); ++played; } });
        for (int i = 0; i < 60; ++i)
        {
            if (p.getNumBands() < 5) p.addSplit (i % 2 == 0 ? 60.0f * (float) (1 + i % 7) : 1000.0f * (float) (1 + i % 9));
            else p.removeSplit (i % p.getNumSplits(), i % p.getNumSplits() + (i % 3 == 0 ? 1 : 0));
            if (i % 5 == 4) undo (p);
            juce::Thread::sleep (2);
        }
        stop = true;
        audio.join();
        check (played > 0 && loudest < 16.0f, "60 edits while audio runs (" + juce::String (played.load()) + " passes, peak " + juce::String (loudest.load(), 2) + ")");
    }
}

/** Some hosts restore sessions on a thread of their own, while audio runs. Here every session has another number of bands. */
void testRestoring (const juce::PluginDescription& effect, const juce::PluginDescription& other)
{
    std::cout << "Several splits: sessions restored on another thread\n";
    StSplitProcessor p;
    p.setPlayConfigDetails (2, 2, 48000.0, 512);
    p.prepareToPlay (48000.0, 512);
    auto& chains = p.getChains();
    juce::MemoryBlock sessions[3];
    juce::String splits[3], counts[3];
    auto describe = [&] { juce::StringArray a; for (int b = 0; b < p.getNumBands(); ++b) a.add (juce::String (chains.getNumSlots (b))); return a.joinIntoString (" "); };
    chains.addPlugin (0, 0, effect);
    chains.addPlugin (1, 0, other);
    for (int i = 0; i < 3; ++i)   // 2, 4 and 6 bands
    {
        if (i > 0) { p.addSplit (100.0f * (float) i); p.addSplit (4000.0f * (float) i); chains.addPlugin (p.getNumBands() - 1, 0, effect); }
        p.getStateInformation (sessions[i]);
        splits[i] = splitsOf (p);
        counts[i] = describe();
    }
    // The first as the versions with one split saved it: without the bands that aren't in use.
    if (auto xml = juce::AudioProcessor::getXmlFromBinary (sessions[0].getData(), (int) sessions[0].getSize()))
    {
        auto* saved = xml->getChildByName ("STATE");
        auto* bands = saved != nullptr ? saved->getChildByName ("CHAINS") : nullptr;
        while (bands != nullptr && bands->getNumChildElements() > 2) bands->removeChildElement (bands->getChildElement (2), true);
        check (bands != nullptr && bands->getNumChildElements() == 2, "one of them saved with two bands only");
        juce::AudioProcessor::copyXmlToBinary (*xml, sessions[0]);
    }

    std::atomic<bool> stop { false };
    std::atomic<float> loudest { 0.0f };
    std::atomic<int> restores { 0 }, seen { 0 };
    std::thread audio ([&] { while (! stop) loudest = juce::jmax (loudest.load(), playNoise (p, 4)); });
    std::thread host ([&]
    {
        for (int i = 0; ! stop; ++i)
        {
            while (restores > seen + 2 && ! stop) std::this_thread::yield();   // the message thread keeps up
            p.setStateInformation (sessions[i % 3].getData(), (int) sessions[i % 3].getSize());
            ++restores;
        }
    });
    const auto end = juce::Time::getMillisecondCounterHiRes() + 1500.0;
    while (juce::Time::getMillisecondCounterHiRes() < end) { const int n = restores; st::pumpMessages (0.005); seen = n; }
    stop = true;
    host.join();
    audio.join();
    check (restores > 10 && loudest < 16.0f, juce::String (restores.load()) + " sessions with 2, 4 and 6 bands while audio runs (peak " + juce::String (loudest.load(), 2) + ")");

    bool same = true;
    for (int i : { 1, 0, 2, 1 })
    {
        std::thread ([&] { p.setStateInformation (sessions[i].getData(), (int) sessions[i].getSize()); }).join();
        for (int k = 0; k < 100 && (splitsOf (p) != splits[i] || describe() != counts[i]); ++k) st::pumpMessages (0.01);
        same &= splitsOf (p) == splits[i] && describe() == counts[i];
    }
    check (same, "... and what is there in the end is the last one (" + splitsOf (p) + ", " + describe() + ")");
}

/** A host may save right after it has restored, before the plug-ins have taken their restored settings: the save must hold those. */
void testSavingAfterRestoring (const juce::PluginDescription& effect)
{
    std::cout << "Saving right after restoring\n" << std::flush;
    StSplitProcessor p;
    p.setPlayConfigDetails (2, 2, 48000.0, 512);
    p.prepareToPlay (48000.0, 512);
    const auto uid = p.getChains().addPlugin (0, 0, effect);
    auto value = [&] { return p.getChains().getInstance (uid)->getParameters()[0]->getValue(); };
    auto set = [&] (float v) { p.getChains().getInstance (uid)->getParameters()[0]->setValueNotifyingHost (v); st::pumpMessages (0.05); };

    set (0.25f);
    const auto wanted = value();
    juce::MemoryBlock session, savedAgain;
    p.getStateInformation (session);
    set (0.75f);
    const auto other = value();
    p.setStateInformation (session.getData(), (int) session.getSize());
    p.getStateInformation (savedAgain);
    st::pumpMessages (0.1);
    const auto restored = value();
    p.setStateInformation (savedAgain.getData(), (int) savedAgain.getSize());
    st::pumpMessages (0.1);
    check (std::abs (wanted - other) > 0.1f && std::abs (restored - wanted) < 0.01f && std::abs (value() - wanted) < 0.01f,
           "a plug-in keeps its restored setting (" + juce::String (wanted, 2) + ", not " + juce::String (other, 2) + "): "
               + juce::String (restored, 2) + ", saved " + juce::String (value(), 2));
}

#if JUCE_MAC
/** What an Audio Unit does when one of its parameters moves by itself or in its own window: it tells whoever listens. */
void reportChange (juce::AudioPluginInstance& plugin)
{
    auto* client = plugin.getAudioUnitClient();
    if (client == nullptr) return;
    AudioUnitEvent e {};
    e.mEventType = kAudioUnitEvent_ParameterValueChange;
    e.mArgument.mParameter = { client->getAudioUnitHandle(), 0, kAudioUnitScope_Global, 0 };
    AUEventListenerNotify (nullptr, nullptr, &e);
}

/** macOS passes such reports on to the message thread, through a timer of its own. If the parameters are still moving while it does, it has
    the next report queued there already when it is done, but no longer knows: a plug-in that is closed at that moment ("Remove split", a
    preset, the end of the session) is called after it is gone, and macOS throws, which takes the DAW down. */
void testClosing (const juce::PluginDescription& effect)
{
    std::cout << "Closing hosted plug-ins whose parameters are moving\n" << std::flush;
    struct Moving : juce::AudioProcessorListener
    {
        void audioProcessorParameterChanged (juce::AudioProcessor* p, int, float) override
        {
            if (heard++ > 0) return;
            reportChange (*static_cast<juce::AudioPluginInstance*> (p));   // it moves on ...
            juce::Thread::sleep (5);                                       // ... and macOS notices while this one is still being passed on
            CFRunLoopStop (CFRunLoopGetCurrent());                         // whatever comes next comes before the second report
        }
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override {}
        int heard = 0;
    };
    int heard = 0;
    auto move = [&] (juce::AudioPluginInstance& plugin)
    {
        Moving moving;
        plugin.addListener (&moving);
        reportChange (plugin);
        st::pumpMessages (1.0);   // until it stops the loop
        plugin.removeListener (&moving);
        heard += moving.heard > 0 ? 1 : 0;
    };
    for (int i = 0; i < 10; ++i)
    {
        StSplitProcessor p;
        p.setPlayConfigDetails (2, 2, 48000.0, 512);
        p.prepareToPlay (48000.0, 512);
        auto& chains = p.getChains();
        const auto removed = chains.addPlugin (0, 0, effect), kept = chains.addPlugin (1, 0, effect);
        st::pumpMessages (0.01);
        move (*chains.getInstance (removed));
        chains.removeSlot (removed);
        chains.handlePendingChanges();
        st::pumpMessages (0.01);
        move (*chains.getInstance (kept));   // goes with the processor
    }
    const int closing = getNumPluginsClosing();
    st::pumpMessages (0.6);
    check (closing > 0 && getNumPluginsClosing() == 0, "they are destroyed from the message loop, soon after");
    check (heard == 20, "removed from a chain, and gone with ST Split itself (" + juce::String (heard) + " of 20 were moving)");
}
#endif

//==============================================================================
void testDisplay (const juce::PluginDescription& effect)
{
    std::cout << "Several splits: display\n";
    StSplitProcessor p;
    p.setPlayConfigDetails (2, 2, 48000.0, 512);
    p.prepareToPlay (48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> owner (p.createEditor());
    owner->setSize (StSplitEditor::designWidth, StSplitEditor::designHeight);
    owner->setVisible (true);
    auto& e = dynamic_cast<StSplitEditor&> (*owner);
    auto& d = e.getDisplay();
    auto& chains = p.getChains();
    auto xFor = [&d] (float hz) { return (float) d.getWidth() * std::log (hz / 20.0f) / std::log (1000.0f); };
    constexpr float stripY = SplitDisplay::headerY + 34.0f;
    auto press = [&d] (juce::Point<float> at) { d.mouseMove (st::testing::mouseEvent (d, at)); st::testing::click (d, at); };
    e.settle();

    // the click in the strip, at the frequency under the pointer
    press ({ xFor (2000.0f), stripY });
    e.settle();
    check (p.getNumBands() == 3 && std::abs (p.getCrossover (1) / 2000.0f - 1.0f) < 0.02f, "a click in the strip adds a split there (" + splitsOf (p) + ")");
    check (e.getSelectedBand() == 2 && e.getStack (2).isVisible() && ! e.getStack (3).isVisible(), "the new band is selected and has its rack");
    // a double-click there adds one and does nothing else
    const auto at = juce::Point<float> (xFor (100.0f), stripY);
    d.mouseMove (st::testing::mouseEvent (d, at));
    st::testing::doubleClick (d, at);
    e.settle();
    check (p.getNumBands() == 4 && std::abs (p.getCrossover (0) / 100.0f - 1.0f) < 0.02f, "a double-click adds only one (" + splitsOf (p) + ")");
    // the band's open area doesn't add splits
    st::testing::click (d, { xFor (200.0f), 260.0f });
    check (p.getNumBands() == 4 && e.getSelectedBand() == 1, "a click further down only selects the band");

    // both splits of a band in the middle move with its handle, and stay as far apart
    {
        const float a = p.getCrossover (1), b = p.getCrossover (2);
        const float y = SplitDisplay::handleBottom + (SplitDisplay::handleTop - SplitDisplay::handleBottom) * 0.5f;   // 0 dB
        const auto from = juce::Point<float> (d.getBandXRange (2).getStart() + d.getBandXRange (2).getLength() * 0.5f, y);
        auto drag = [&] (float dx) { d.mouseDrag (st::testing::mouseEvent (d, from + juce::Point<float> (dx, 0.0f))); };
        d.mouseDown (st::testing::mouseEvent (d, from));
        drag (10.0f);
        drag (80.0f);
        const float a2 = p.getCrossover (1), b2 = p.getCrossover (2);
        drag (900.0f);
        const float b3 = p.getCrossover (2), a3 = p.getCrossover (1);
        d.mouseUp (st::testing::mouseEvent (d, from + juce::Point<float> (900.0f, 0.0f)));
        check (a2 > a * 1.5f && std::abs ((b2 / a2) / (b / a) - 1.0f) < 0.01f, "a middle band moves as a whole");
        check (std::abs (b3 - 20000.0f) < 1.0f && std::abs ((b3 / a3) / (b / a) - 1.0f) < 0.01f, "... as far as there is room, without getting narrower");
        undo (p);
        e.settle();
        check (std::abs (p.getCrossover (1) / a - 1.0f) < 0.01f && std::abs (p.getCrossover (2) / b - 1.0f) < 0.01f, "one undo puts both back (" + splitsOf (p) + ")");
    }

    // which band stays
    chains.addPlugin (1, 0, effect);
    check (d.bandToKeep (0) == 1 && d.bandToKeep (1) == 1 && d.bandToKeep (2) == 2, "removing a split keeps the band that has plug-ins");
    chains.addPlugin (2, 0, effect);
    check (d.bandToKeep (1) == -1, "... and asks when both have some");
    d.removeSplit (1, 1);
    e.settle();
    check (p.getNumBands() == 3 && e.getSelectedBand() == 1 && chains.getNumSlots (1) == 1 && ! e.getStack (3).isVisible(), "the joined band is selected");

    // undo with the window open, the selected band gone
    d.addSplit (6000.0f);
    e.settle();
    check (e.getSelectedBand() == 3, "the top band is selected");
    undo (p);
    e.settle();
    check (p.getNumBands() == 3 && e.getSelectedBand() == 2 && ! e.getStack (3).isVisible(), "undo: the selection moves to a band that is there");

    // as close together as they go: racks and handles stay apart and inside the window
    auto apart = [&] (const juce::String& what)
    {
        e.settle();
        bool ok = true;
        for (int b = 0; b < p.getNumBands(); ++b)
        {
            const auto r = d.getStackArea (b, 60);
            ok &= r.getX() >= 0 && r.getRight() <= d.getWidth() && r.getWidth() >= 130;
            if (b > 0) ok &= r.getX() >= d.getStackArea (b - 1, 60).getRight();
        }
        check (ok, what + ": racks side by side, inside the window (" + splitsOf (p) + ")");
    };
    while (p.getNumBands() < kMaxBands)
    {
        int widest = 0;
        for (int b = 0; b < p.getNumBands(); ++b) if (d.getBandXRange (b).getLength() > d.getBandXRange (widest).getLength()) widest = b;
        d.addSplit (20.0f * std::pow (1000.0f, (d.getBandXRange (widest).getStart() + 0.5f * d.getBandXRange (widest).getLength()) / (float) d.getWidth()));
        e.settle();
    }
    apart ("six bands");
    for (int i = 0; i < p.getNumSplits(); ++i) p.setCrossover (i, 20.0f, true);
    apart ("all splits at the bottom");
    for (int i = p.getNumSplits(); --i >= 0;) p.setCrossover (i, 20000.0f, true);
    apart ("all splits at the top");
    // (at 100 Hz: a click on a split's slope tab, and they reach far to the left here, would open a real menu on the screen)
    const juce::Point<float> free { xFor (100.0f), stripY };
    press (free);
    check (p.getNumBands() == kMaxBands, "no seventh band");
    d.removeSplit (0, 0);
    e.settle();
    const int bands = p.getNumBands();
    press (free);
    check (bands == kMaxBands - 1 && p.getNumBands() == kMaxBands, "... where a click adds one if there is room");
}
/** The card in the multiview. */
void testCard (const juce::PluginDescription& effect, const juce::PluginDescription& other)
{
    std::cout << "The card in the multiview\n";
    auto report = [] (bool ok, const juce::String& what) { check (ok, what); };
    StSplitProcessor p;
    p.prepareToPlay (48000.0, 512);
    p.setCrossover (0, 220.0f, true);
    p.getChains().addPlugin (0, 0, other);
    p.addSplit (2200.0f);
    p.getChains().addPlugin (1, 0, effect);
    p.getChains().addPlugin (1, 1, other);
    p.getChains().addPlugin (2, 0, effect);
    p.getChains().addPlugin (2, 1, effect);
    p.getChains().handlePendingChanges();
    st::pumpMessages (0.4);
    setBand (p, 0, "level", -1.5f);
    setBand (p, 1, "level", 3.0f);
    p.getChains().setSlotBypassed (p.getChains().getSlots (2)[1].uid, true);
    p.getChains().handlePendingChanges();
    check (! p.chainInAnalyzer.isActive(), "no taps without a card");
    st::testing::checkCard (p, report);
    check (! p.chainInAnalyzer.isActive() && ! p.chainOutAnalyzer.isActive(), "the taps go off with the card");

    auto view = p.createStripView();
    auto* card = dynamic_cast<SplitStrip*> (view.get());
    if (card == nullptr) { check (false, "it is a SplitStrip"); return; }
    card->setSize (680, 148);
    card->tick (0.03);
    check (p.chainInAnalyzer.isActive() && p.chainOutAnalyzer.isActive(), "an open card listens to the plug-ins");
    check (card->getSelectedBand() == 1 && card->getNumKnobs() == 4, "starts with the middle band, four knobs");
    const auto area = card->getPluginArea (2, 0);
    check (! area.isEmpty() && card->pictureArea().contains (area), "a plug-in has its place in the rack");
    st::testing::click (*card, area.getCentre());
    p.getChains().handlePendingChanges();
    check (p.getChains().getSlots (2)[0].bypassed && card->getSelectedBand() == 2, "a click switches the plug-in off and selects its band");
    st::testing::click (*card, area.getCentre());
    p.getChains().handlePendingChanges();
    check (! p.getChains().getSlots (2)[0].bypassed, "and on again");
    {
        auto second = p.createStripView();
        second->setSize (300, 116);
        dynamic_cast<st::CardView*> (second.get())->tick (0.03);
    }
    check (p.chainInAnalyzer.isActive(), "another card that goes leaves the taps to this one");

    // every number of bands, also with more plug-ins than there is room for
    for (int i = 0; i < 4; ++i) p.getChains().addPlugin (0, 1, other);
    for (float hz : { 700.0f, 6000.0f, 90.0f })
    {
        p.addSplit (hz);
        p.getChains().handlePendingChanges();
        for (auto& s : st::testing::cardSizes())
        {
            card->setSize (s.getWidth(), s.getHeight());
            card->tick (0.03);
            (void) card->createComponentSnapshot (card->getLocalBounds());
        }
    }
    st::pumpMessages (0.3);
    check (p.getNumBands() == 6, "six bands");
    if (const auto folder = juce::SystemStats::getEnvironmentVariable ("ST_CARD_SHOTS", {}); folder.isNotEmpty())
    {
        st::testing::CardSound sound (p);
        st::testing::shootCard (p, juce::File (folder).getChildFile ("Split six bands.png"), [&sound] { sound.play (1.0 / 30.0); });
    }
    view.reset();

    // bypassed: the bands' own sum, whatever is set
    StSplitProcessor clean, off;
    for (auto* q : { &clean, &off }) q->prepareToPlay (48000.0, 512);
    setBand (off, 0, "level", 12.0f);
    setBand (off, 1, "mute", 1.0f);
    off.param (ids::inputGain).setValueNotifyingHost (0.9f);
    off.param (ids::outputGain).setValueNotifyingHost (0.1f);
    off.param (ids::bypass).setValueNotifyingHost (1.0f);
    float most = 0.0f, loudest = 0.0f;
    juce::MidiBuffer midi;
    for (int block = 0, at = 0; block < 60; ++block)
    {
        juce::AudioBuffer<float> a (2, 512), b (2, 512);
        for (int i = 0; i < 512; ++i, ++at) for (int c = 0; c < 2; ++c) { a.setSample (c, i, 0.3f * noiseAt (at)); b.setSample (c, i, 0.3f * noiseAt (at)); }
        clean.processBlock (a, midi);
        off.processBlock (b, midi);
        if (block > 30) for (int i = 0; i < 512; ++i) { most = juce::jmax (most, std::abs (a.getSample (0, i) - b.getSample (0, i))); loudest = juce::jmax (loudest, std::abs (a.getSample (0, i))); }
    }
    check (loudest > 0.05f && most < 1.0e-5f, "bypassed: what an untouched instance gives (" + juce::String (most, 7) + ")");
    off.presets.loadPreset (1);
    check (off.param (ids::bypass).getValue() > 0.5f, "a preset leaves the bypass alone");
}

}

int runSplitTests (const juce::PluginDescription& effect, const juce::PluginDescription& other)
{
    failures = 0;
    testEngine();
    testProcessor (effect, other);
    testSavingAfterRestoring (effect);
   #if JUCE_MAC
    testClosing (effect);
   #endif
    testRestoring (effect, other);
    testDisplay (effect);
    testCard (effect, other);
    return failures;
}
