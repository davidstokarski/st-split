// Sessions, presets and automation of released versions must come back unchanged: loads states saved by the real
// 0.1.0 / 0.1.1 binaries (tests/fixtures, see the README there) and compares every parameter, the chains with their
// plug-ins' settings, the latency, the stored view settings and the sound.
//   StSplitPluginTests --state-compat
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "StateFixtures.h"
#include <st_shell/testing/st_test_app.h>
#if JUCE_MAC
 #include <AudioToolbox/AudioToolbox.h>
 #include <dlfcn.h>
 #pragma clang diagnostic ignored "-Wnullable-to-nonnull-conversion"   // AudioToolbox C API in tests
#endif

using namespace stsplit;

int runStateCompat();

namespace
{
// Normalised values. The table has 9 decimals and log / skew ranges go through pow / log, which may differ in the last
// bit of a float between platforms: 1e-6 is a few of those bits, and far below any parameter's smallest step.
constexpr float kValueTolerance = 1.0e-6f;
// Plain values, relative to the size of the value (or of the range, around 0).
constexpr double kPlainTolerance = 2.0e-6;

const char* const versions[] = { "0.1.0", "0.1.1" };
const char* const allStates[] = { "default", "dense", "dense_audible", "chains", "chains_full", "chains_latency", "chains_bypass",
                                  "analyzer0", "analyzer1", "analyzer2", "preset_a", "preset_b", "preset_saved",
                                  "sweep000", "sweep010", "sweep025", "sweep050", "sweep075", "sweep090", "sweep100" };
#if JUCE_MAC
constexpr bool hostsAppleAus = true;    // the chains hold Apple's Audio Units: elsewhere they are simply "not supported"
#else
constexpr bool hostsAppleAus = false;
#endif

int checks = 0, failures = 0;
void check (bool ok, const juce::String& what)
{
    ++checks;
    if (! ok) { ++failures; std::cout << "FAIL: " << what << "\n"; }
}

/** Many comparisons of one kind as one check: reports how many failed and the first few. */
struct Tally
{
    juce::String what;
    int count = 0, bad = 0;
    juce::StringArray examples;
    double worst = 0.0;

    explicit Tally (const juce::String& w) : what (w) {}
    ~Tally() { check (bad == 0 && count > 0, what + ": " + juce::String (bad) + " of " + juce::String (count) + " wrong. " + examples.joinIntoString ("; ")); }
    void add (bool ok, const juce::String& example)
    {
        ++count;
        if (! ok) { ++bad; if (examples.size() < 6) examples.add (example); }
    }
    void isNear (double got, double expected, double tolerance, const juce::String& name)
    {
        const double d = std::abs (got - expected);
        worst = juce::jmax (worst, d);
        add (d <= tolerance, name + " = " + juce::String (got, 7) + ", was " + juce::String (expected, 7));
    }
};

//==============================================================================
/** A fixture file (embedded, so the tool runs anywhere); ".gz" files come back unpacked. Empty when missing. */
juce::MemoryBlock fixture (const juce::String& fileName)
{
    for (int i = 0; i < StateFixtures::namedResourceListSize; ++i)
    {
        if (fileName != StateFixtures::originalFilenames[i]) continue;
        int size = 0;
        const char* data = StateFixtures::getNamedResource (StateFixtures::namedResourceList[i], size);
        juce::MemoryBlock mb;
        if (! fileName.endsWith (".gz")) { mb.append (data, (size_t) size); return mb; }
        juce::MemoryInputStream in (data, (size_t) size, false);
        juce::GZIPDecompressorInputStream z (&in, false, juce::GZIPDecompressorInputStream::gzipFormat);
        z.readIntoMemoryBlock (mb);
        return mb;
    }
    check (false, "fixture " + fileName + " is there");
    return {};
}

juce::StringArray csvRow (const juce::String& line)
{
    juce::StringArray a;
    juce::String cell;
    bool quoted = false;
    for (auto t = line.getCharPointer(); ! t.isEmpty();)
    {
        const auto c = t.getAndAdvance();
        if (c == '"' && quoted && *t == '"') { cell << '"'; ++t; }
        else if (c == '"') quoted = ! quoted;
        else if (c == ',' && ! quoted) { a.add (cell); cell.clear(); }
        else cell << juce::String::charToString (c);
    }
    a.add (cell);
    return a;
}

/** The parameter table of the released plug-in. */
struct Released
{
    struct Param
    {
        juce::String id, name, label, choices;
        juce::uint32 hostId = 0;
        float def = 0.0f;
        int steps = 0;
        std::map<int, juce::String> text;            // percent of the range -> host text
        std::map<juce::String, float> values;        // state -> normalised value the old plug-in had after loading it
    };
    std::vector<Param> params;                       // in host order (without the VST3 wrapper's own bypass)
    std::map<juce::String, int> latency;
    std::vector<juce::uint32> auList;
    struct Hosted { int index; juce::String name; float value; };
    std::map<juce::String, std::vector<Hosted>> hosted;   // slot uid -> the Audio Unit's parameters as the old plug-in left them

    Released()
    {
        auto lines = juce::StringArray::fromLines (fixture ("released-params.csv").toString());
        const auto head = csvRow (lines[0]);
        for (int l = 1; l < lines.size(); ++l)
        {
            const auto c = csvRow (lines[l]);
            if (c.size() != head.size()) continue;
            auto at = [&] (const char* column) { return c[head.indexOf (column)]; };
            if (at ("param_id") == "-") continue;
            Param p;
            p.id = at ("param_id");
            p.name = at ("name");
            p.label = at ("label");
            p.choices = at ("choices");
            p.hostId = (juce::uint32) at ("vst3_id").getLargeIntValue();
            p.def = at ("default").getFloatValue();
            p.steps = at ("steps").getIntValue();
            for (int i = 0; i < head.size(); ++i)
                if (head[i].startsWith ("text_")) p.text[head[i].substring (5).getIntValue()] = c[i];
            for (auto* s : allStates) p.values[s] = at (s).getFloatValue();
            params.push_back (p);
        }
        for (auto& line : juce::StringArray::fromLines (fixture ("released-host.csv").toString()))
        {
            const auto c = csvRow (line);
            if (c[0].startsWith ("latency_")) latency[c[0].substring (8)] = c[1].getIntValue();
            if (c[0] == "au_parameter_list") for (int i = 1; i < c.size(); ++i) auList.push_back ((juce::uint32) c[i].getLargeIntValue());
        }
        for (auto& line : juce::StringArray::fromLines (fixture ("released-hosted.csv").toString()))
        {
            const auto c = csvRow (line);
            if (c.size() == 6 && c[0] != "state") hosted[c[1]].push_back ({ c[3].getIntValue(), c[4], c[5].getFloatValue() });
        }
    }
};

juce::RangedAudioParameter* ranged (juce::AudioProcessorParameter* p) { return dynamic_cast<juce::RangedAudioParameter*> (p); }
int stepsOf (const juce::AudioProcessorParameter& p) { return p.getNumSteps() < 1000 ? p.getNumSteps() : 0; }

/** Host-side ID of a parameter, as the JUCE VST3 and AU wrappers make it. */
juce::uint32 hostIdOf (const juce::String& paramId) { return (juce::uint32) paramId.hashCode() & 0x7fffffffu; }

void load (StSplitProcessor& p, const juce::MemoryBlock& mb)
{
    p.setStateInformation (mb.getData(), (int) mb.getSize());
    p.getChains().handlePendingChanges();
}

juce::MemoryBlock save (StSplitProcessor& p)
{
    juce::MemoryBlock mb;
    p.getStateInformation (mb);
    return mb;
}

/** Plain parameter values in a saved state. */
std::map<juce::String, double> plainValues (const juce::MemoryBlock& mb)
{
    std::map<juce::String, double> m;
    if (auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize()))
        if (auto* s = xml->getChildByName ("STATE"))
            for (auto* e : s->getChildWithTagNameIterator ("PARAM")) m[e->getStringAttribute ("id")] = e->getDoubleAttribute ("value");
    return m;
}

void expectValues (StSplitProcessor& p, const Released& rel, const juce::String& state, const juce::String& what, const juce::StringArray& except = {})
{
    Tally t (what);
    for (auto& r : rel.params)
    {
        if (except.contains (r.id)) continue;
        if (auto* q = p.apvts.getParameter (r.id)) t.isNear (q->getValue(), r.values.at (state), kValueTolerance, r.id);
        else t.add (false, r.id + " is gone");
    }
}

double plainTolerance (double value, const juce::RangedAudioParameter& q)
{
    const auto& range = q.getNormalisableRange();
    const bool aroundZero = range.start <= 0.0f;
    return kPlainTolerance * juce::jmax (std::abs (value), aroundZero ? (double) (range.end - range.start) : 0.0);
}

//==============================================================================
/** What hosts key automation on: IDs, order, names, steps, defaults, ranges. New parameters may only follow the old ones. */
void testParameters (const Released& rel)
{
    std::cout << "  parameters\n";
    check (rel.params.size() == 15 && rel.auList.size() == 15, "the released table has all 15 parameters");
    check (JucePlugin_ManufacturerCode == 0x53744175 && JucePlugin_PluginCode == 0x53747370 && JucePlugin_IsSynth == 0,
           "plug-in identity ('Stsp' 'StAu', an effect): hosts find the plug-in of an old session by it");

    StSplitProcessor p;
    const auto& params = p.getParameters();
    Tally order ("same parameters at the same index"), names ("parameter names"), steps ("number of steps"), defaults ("defaults"),
          text ("text at fixed points of the range"), choices ("choices"), hostIds ("host IDs (VST3 / AU automation)"), labels ("units"), automatable ("automatable");
    for (size_t i = 0; i < rel.params.size(); ++i)
    {
        const auto& r = rel.params[i];
        auto* q = (int) i < params.size() ? ranged (params[(int) i]) : nullptr;
        order.add (q != nullptr && q->paramID == r.id, r.id + " -> " + (q != nullptr ? q->paramID : juce::String ("nothing")));
        hostIds.add (q != nullptr && hostIdOf (q->paramID) == r.hostId, r.id);
        q = p.apvts.getParameter (r.id);   // the rest by ID, so that one moved parameter isn't 500 errors
        if (q == nullptr) continue;
        names.add (q->getName (200) == r.name, r.id + " \"" + q->getName (200) + "\", was \"" + r.name + "\"");
        labels.add (q->getLabel() == r.label, r.id);
        automatable.add (q->isAutomatable(), r.id);
        steps.add (stepsOf (*q) == r.steps, r.id + " has " + juce::String (stepsOf (*q)) + ", had " + juce::String (r.steps));
        defaults.isNear (q->getDefaultValue(), r.def, kValueTolerance, r.id);
        for (auto& [percent, t] : r.text)
            text.add (q->getText ((float) percent * 0.01f, 200) == t, r.id + " at " + juce::String (percent) + "%: " + q->getText ((float) percent * 0.01f, 200) + ", was " + t);
        if (r.steps > 0)
        {
            juce::StringArray c;
            for (int k = 0; k < stepsOf (*q); ++k) c.add (q->getText ((float) k / (float) juce::jmax (1, stepsOf (*q) - 1), 200));
            choices.add (c.joinIntoString ("|") == r.choices, r.id + ": " + c.joinIntoString ("|"));
        }
    }

    // Logic's parameter list is sorted by version hint, then ID: new parameters need a higher hint to stay behind the old ones
    struct Entry { juce::uint32 id; int hint; };
    std::vector<Entry> au;
    for (auto* q : params) au.push_back ({ hostIdOf (ranged (q)->paramID), q->getVersionHint() });
    std::sort (au.begin(), au.end(), [] (auto a, auto b) { return a.hint != b.hint ? a.hint < b.hint : a.id < b.id; });
    Tally list ("the AU's parameter list starts with the released one");
    for (size_t i = 0; i < rel.auList.size(); ++i)
        list.add (i < au.size() && au[i].id == rel.auList[i], "position " + juce::String ((int) i));
}

/** Normalised -> plain over the whole range: the sweep states hold the plain value of every parameter at each point. */
void testRanges (const Released& rel)
{
    std::cout << "  ranges\n";
    StSplitProcessor p;
    for (auto* v : versions)
    {
        Tally t (juce::String ("plain values across the range as in ") + v);
        for (int percent : { 0, 10, 25, 50, 75, 90, 100 })
        {
            const auto old = plainValues (fixture (juce::String (v) + "-sweep" + juce::String (percent).paddedLeft ('0', 3) + ".vst3.gz"));
            for (auto& r : rel.params)
            {
                auto* q = p.apvts.getParameter (r.id);
                const auto it = old.find (r.id);
                if (q == nullptr || it == old.end()) { t.add (false, r.id + " missing"); continue; }
                t.isNear (q->convertFrom0to1 ((float) percent * 0.01f), it->second, plainTolerance (it->second, *q), r.id + " at " + juce::String (percent) + "%");
            }
        }
        std::cout << "    " << v << ": " << t.count << " points, largest difference " << t.worst << "\n";
    }
}

//==============================================================================
/** One SLOT of a saved state. */
struct SavedSlot
{
    int band = 0;
    juce::String uid, plugin, name, state, file, format, version;   // plugin: the whole PLUGIN element
    bool bypassed = false;
    bool isApple() const { return file.endsWith (",appl"); }
};

std::vector<SavedSlot> slotsIn (const juce::XmlElement* state)   // the STATE element
{
    std::vector<SavedSlot> result;
    const auto* chains = state != nullptr ? state->getChildByName ("CHAINS") : nullptr;
    if (chains == nullptr) return result;
    int band = 0;
    for (auto* b : chains->getChildWithTagNameIterator ("BAND"))
    {
        for (auto* s : b->getChildWithTagNameIterator ("SLOT"))
        {
            SavedSlot r;
            r.band = band;
            r.uid = s->getStringAttribute ("uid");
            r.bypassed = s->getBoolAttribute ("bypass");
            r.state = s->getStringAttribute ("state");
            if (auto* p = s->getChildByName ("PLUGIN"))
            {
                r.plugin = p->toString (juce::XmlElement::TextFormat().singleLine().withoutHeader());
                r.name = p->getStringAttribute ("name");
                r.file = p->getStringAttribute ("file");
                r.format = p->getStringAttribute ("format");
                r.version = p->getStringAttribute ("version");
            }
            result.push_back (r);
        }
        ++band;
    }
    return result;
}

std::vector<SavedSlot> slotsIn (const juce::MemoryBlock& mb)
{
    const auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
    return slotsIn (xml != nullptr ? xml->getChildByName ("STATE") : nullptr);
}

/** Stored view settings (the UI element), "-" when not there. */
juce::String uiIn (const juce::MemoryBlock& mb, const char* key)
{
    const auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
    const auto* ui = xml != nullptr ? xml->getChildByName ("UI") : nullptr;
    return ui != nullptr ? ui->getStringAttribute (key, "-") : juce::String ("-");
}

juce::MemoryBlock decoded (const juce::String& state)
{
    juce::MemoryBlock mb;
    return mb.fromBase64Encoding (state) ? mb : juce::MemoryBlock();
}

/** The same settings of a hosted plug-in? Audio Units save a property list, whose bytes may come in another order. */
bool sameSettings (const juce::MemoryBlock& a, const juce::MemoryBlock& b)
{
    if (a == b) return true;
   #if JUCE_MAC
    auto parse = [] (const juce::MemoryBlock& mb) -> CFPropertyListRef
    {
        CFDataRef data = CFDataCreate (nullptr, static_cast<const UInt8*> (mb.getData()), (CFIndex) mb.getSize());
        CFPropertyListRef list = CFPropertyListCreateWithData (nullptr, data, kCFPropertyListImmutable, nullptr, nullptr);
        CFRelease (data);
        return list;
    };
    const auto x = parse (a), y = parse (b);
    const bool same = x != nullptr && y != nullptr && CFEqual (x, y);
    if (x != nullptr) CFRelease (x);
    if (y != nullptr) CFRelease (y);
    return same;
   #else
    return false;
   #endif
}

/** Does this Mac have the Audio Units the fixtures were made with? Their settings and sound are Apple's otherwise. */
bool sameAppleAus (const std::vector<SavedSlot>& saved)
{
    if (! hostsAppleAus) return false;
    const auto installed = listAudioUnitEffects();
    for (auto& s : saved)
        if (s.isApple())
            if (std::none_of (installed.begin(), installed.end(), [&] (auto& d) { return d.fileOrIdentifier == s.file && d.version == s.version; }))
                return false;
    return true;
}

/** The chains of `p` are those of the saved state: slots, order, bypass, live plug-ins and their settings. */
void expectChains (StSplitProcessor& p, const Released& rel, const std::vector<SavedSlot>& saved, const juce::String& what)
{
    auto& chains = p.getChains();
    Tally structure (what + ": slots, order, bypass, plug-ins"), settings (what + ": hosted plug-ins' parameters"), blobs (what + ": hosted plug-ins' states");
    const bool sameAus = sameAppleAus (saved);
    size_t i = 0;
    for (int b = 0; b < kMaxBands; ++b)
        for (auto& s : chains.getSlots (b))
        {
            if (i >= saved.size()) { structure.add (false, "extra slot " + s.name); break; }
            const auto& old = saved[i++];
            structure.add (old.band == b && s.uid == old.uid && s.bypassed == old.bypassed && s.name == old.name
                               && chains.getDescription (s.uid).fileOrIdentifier == old.file, "band " + juce::String (b) + " " + s.name + ", was " + old.name);
            const bool shouldRun = old.isApple() && hostsAppleAus;
            auto* instance = chains.getInstance (s.uid);
            structure.add ((s.status == ChainHost::Status::ready) == shouldRun && (instance != nullptr) == shouldRun,
                           s.name + (shouldRun ? " doesn't run: " + s.error : juce::String (" runs?")));
            if (! shouldRun) structure.add (s.status == ChainHost::Status::failed && s.error.isNotEmpty(), s.name + " should be shown as missing");
            if (instance == nullptr) continue;

            const auto& params = instance->getParameters();
            if (const auto known = rel.hosted.find (s.uid); known != rel.hosted.end())
            {
                settings.add ((int) known->second.size() == params.size() || ! sameAus, s.name + " has " + juce::String (params.size()) + " parameters");
                for (auto& h : known->second)
                    if (h.index < params.size()) settings.isNear (params[h.index]->getValue(), h.value, 1.0e-5, s.name + " " + h.name);
            }
            if (sameAus)
            {
                juce::MemoryBlock now;
                instance->getStateInformation (now);
                blobs.add (sameSettings (now, decoded (old.state)), s.name);
            }
        }
    structure.add (i == saved.size(), juce::String ((int) i) + " slots, were " + juce::String ((int) saved.size()));
    if (settings.count == 0) settings.add (true, {});   // no hosted plug-ins here
    if (blobs.count == 0) blobs.add (true, {});
}

/** The chains written by a build are those of the old state. */
void expectSavedChains (const std::vector<SavedSlot>& now, const std::vector<SavedSlot>& old, const juce::String& what)
{
    Tally t (what);
    t.add (now.size() == old.size(), juce::String ((int) now.size()) + " slots, were " + juce::String ((int) old.size()));
    const bool sameAus = sameAppleAus (old);
    for (size_t i = 0; i < juce::jmin (now.size(), old.size()); ++i)
    {
        const auto &a = now[i], &b = old[i];
        t.add (a.band == b.band && a.uid == b.uid && a.bypassed == b.bypassed && a.plugin == b.plugin, "slot " + b.name);
        const bool runs = b.isApple() && hostsAppleAus;
        if (! runs) t.add (a.state == b.state, b.name + " lost its settings");   // kept as they were until the plug-in is back
        else if (sameAus) t.add (sameSettings (decoded (a.state), decoded (b.state)), b.name + " settings");
    }
}

void openEditor (StSplitProcessor& p)
{
    std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
    ed->setSize (StSplitEditor::designWidth, StSplitEditor::designHeight);
    juce::Image img (juce::Image::ARGB, ed->getWidth(), ed->getHeight(), true);
    { juce::Graphics g (img); ed->paintEntireComponent (g, true); }
    st::pumpMessages (0.05);
    { juce::Graphics g (img); ed->paintEntireComponent (g, true); }
}

//==============================================================================
/** Every saved state, the way a host restores it: into a prepared instance, then the editor opens. */
void testStates (const Released& rel)
{
    std::cout << "  states\n";
    double worstPlain = 0.0;
    for (auto* v : versions)
        for (auto* s : allStates)
        {
            const auto name = juce::String (v) + " " + s;
            const auto blob = fixture (juce::String (v) + "-" + s + ".vst3.gz");
            const auto saved = slotsIn (blob);
            check (saved.empty() != (juce::String (s).startsWith ("chains") || juce::String (s).startsWith ("analyzer") || juce::String (s) == "preset_saved"),
                   name + " has the chains it should have");
            StSplitProcessor p;
            p.setPlayConfigDetails (2, 2, 48000.0, 512);
            p.prepareToPlay (48000.0, 512);
            load (p, blob);
            expectValues (p, rel, s, name + " loads with the old values");
            expectChains (p, rel, saved, name);
            st::pumpMessages (0.02);   // stateRestored, the latency change
            if (saved.empty() || sameAppleAus (saved))
                check (p.getLatencySamples() == rel.latency.at (s), name + " latency " + juce::String (p.getLatencySamples()) + ", was " + juce::String (rel.latency.at (s)));

            // plain values against the session file itself
            {
                Tally t (name + " plain values");
                for (auto& [id, plain] : plainValues (blob))
                    if (auto* q = p.apvts.getParameter (id)) t.isNear (q->convertFrom0to1 (q->getValue()), plain, plainTolerance (plain, *q), id);
                worstPlain = juce::jmax (worstPlain, t.worst);
            }

            // opening the editor must not touch the sound, nor a stored analyser mode or band
            openEditor (p);
            expectValues (p, rel, s, name + " unchanged after the editor was open");
            expectChains (p, rel, saved, name + " after the editor was open");
            for (auto* key : { "analyzer", "selectedBand" })
                if (const auto old = uiIn (blob, key); old != "-")
                    check (uiIn (save (p), key).getIntValue() == old.getIntValue(), name + " keeps " + key + " " + old + " (now " + uiIn (save (p), key) + ")");
            if (juce::String (s).startsWith ("analyzer"))
                check (uiIn (blob, "analyzer") == juce::String (s).getLastCharacters (1), name + " stores that analyser mode");

            // save -> load -> save
            const auto again = save (p);
            expectSavedChains (slotsIn (again), saved, name + " saved again: the same chains");
            StSplitProcessor q;
            load (q, again);
            expectValues (q, rel, s, name + " after another save and load");
            expectChains (q, rel, saved, name + " after another save and load");
            const auto a = plainValues (again), b = plainValues (save (q));
            check (a.size() >= rel.params.size() && b.size() == a.size(), name + " saves every parameter");
            st::pumpMessages (0.01);
        }
    std::cout << "    largest plain difference to the session files " << worstPlain << "\n";

    for (auto* v : versions)
        for (auto* s : { "default", "dense", "chains" })
        {
            StSplitProcessor p;
            const auto blob = fixture (juce::String (v) + "-" + s + ".au.gz");
            load (p, blob);
            expectValues (p, rel, s, juce::String (v) + " " + s + " (AU) loads with the old values");
            expectChains (p, rel, slotsIn (blob), juce::String (v) + " " + s + " (AU)");
        }

    // one instance, one session after another: nothing of the previous one stays
    {
        StSplitProcessor p;
        p.setPlayConfigDetails (2, 2, 48000.0, 512);
        p.prepareToPlay (48000.0, 512);
        for (auto* s : { "dense", "chains", "default", "chains_full", "chains_latency", "chains", "preset_saved", "sweep100", "default" })
        {
            const auto blob = fixture (juce::String ("0.1.1-") + s + ".vst3.gz");
            load (p, blob);
            st::pumpMessages (0.02);
            expectValues (p, rel, s, juce::String (s) + " loaded over another session");
            expectChains (p, rel, slotsIn (blob), juce::String (s) + " loaded over another session");
        }
    }
}

/** The preset name of a session, and user presets saved by the old versions. */
void testPresets (const Released& rel)
{
    std::cout << "  presets\n";
    for (auto* v : versions)
    {
        StSplitProcessor p;
        load (p, fixture (juce::String (v) + "-preset_b.vst3.gz"));
        st::pumpMessages (0.02);
        check (p.presets.getCurrentName() == "Sub Split 120 Hz", juce::String (v) + " session keeps its preset name");
        const int i = p.presets.getCurrentIndex();
        check (juce::isPositiveAndBelow (i, (int) p.presets.getPresets().size()) && p.presets.getPresets()[(size_t) i].name == "Sub Split 120 Hz",
               juce::String (v) + " session finds its factory preset again");
        p.presets.loadPreset (i);
        expectValues (p, rel, "preset_a", juce::String (v) + ": that factory preset has the old values");

        juce::TemporaryFile temp (".stpreset");
        const auto preset = fixture (juce::String (v) + "-user.stpreset.gz");
        temp.getFile().replaceWithData (preset.getData(), preset.getSize());
        const auto xml = juce::parseXML (preset.toString());
        const auto saved = slotsIn (xml != nullptr ? xml->getChildByName ("STATE") : nullptr);
        check (saved.size() == 7, juce::String (v) + " user preset holds the chains");

        StSplitProcessor q;
        load (q, fixture (juce::String (v) + "-chains_full.vst3.gz"));   // what was there before must not shine through
        check (q.presets.loadPresetFile (temp.getFile()), juce::String (v) + " user preset loads");
        q.getChains().handlePendingChanges();
        expectValues (q, rel, "preset_saved", juce::String (v) + " user preset has the old values");
        expectChains (q, rel, saved, juce::String (v) + " user preset");
        check (q.presets.getCurrentName() == "Chain Preset", juce::String (v) + " user preset name");
        st::pumpMessages (0.01);

        // written again (as PresetManager::saveUserPreset does, but not into the user's preset folder) and loaded elsewhere
        {
            q.getChains().flushStates();
            juce::XmlElement root ("STPreset");
            root.setAttribute ("name", "Chain Preset");
            root.addChildElement (q.apvts.copyState().createXml().release());
            juce::TemporaryFile copy (".stpreset");
            root.writeTo (copy.getFile());
            StSplitProcessor r;
            check (r.presets.loadPresetFile (copy.getFile()), juce::String (v) + " user preset saved again loads");
            r.getChains().handlePendingChanges();
            expectValues (r, rel, "preset_saved", juce::String (v) + " user preset after another save");
            expectChains (r, rel, saved, juce::String (v) + " user preset after another save");
            r.presets.loadPreset (0);
            r.getChains().handlePendingChanges();
            expectValues (r, rel, "default", "Init after it has the old defaults");
            check (r.getChains().getNumSlots (0) + r.getChains().getNumSlots (1) == 0, "... and empty chains");
        }
        st::pumpMessages (0.01);
    }
}

/** Missing, unknown and broken parts of a state. */
void testOddStates (const Released& rel)
{
    std::cout << "  incomplete and odd states\n";
    const auto source = fixture ("0.1.1-analyzer2.vst3.gz");
    const auto saved = slotsIn (source);
    auto edited = [&source] (const std::function<void (juce::XmlElement&)>& edit)
    {
        auto xml = juce::AudioProcessor::getXmlFromBinary (source.getData(), (int) source.getSize());
        if (xml != nullptr) edit (*xml);
        juce::MemoryBlock mb;
        if (xml != nullptr) juce::AudioProcessor::copyXmlToBinary (*xml, mb);
        return mb;
    };
    auto expectIntact = [&] (const juce::String& what, const std::function<void (juce::XmlElement&)>& edit)
    {
        StSplitProcessor p;
        load (p, edited (edit));
        openEditor (p);
        expectValues (p, rel, "analyzer2", what);
        expectChains (p, rel, saved, what);
    };
    auto chainsOf = [] (juce::XmlElement& x) { return x.getChildByName ("STATE")->getChildByName ("CHAINS"); };

    expectIntact ("no UI state", [] (juce::XmlElement& x) { x.deleteAllChildElementsWithTagName ("UI"); });
    expectIntact ("empty UI state", [] (juce::XmlElement& x) { x.getChildByName ("UI")->removeAllAttributes(); });
    expectIntact ("no version", [] (juce::XmlElement& x) { x.removeAttribute ("version"); });
    expectIntact ("unknown UI properties, children, parameters and slot content", [&] (juce::XmlElement& x)
    {
        auto* ui = x.getChildByName ("UI");
        ui->setAttribute ("fromTheFuture", "yes");
        ui->createNewChildElement ("Panel")->setAttribute ("open", 1);
        auto* p = x.getChildByName ("STATE")->createNewChildElement ("PARAM");
        p->setAttribute ("id", "b1_unknown");
        p->setAttribute ("value", 0.5);
        x.getChildByName ("STATE")->createNewChildElement ("SOMETHING");
        auto* slot = chainsOf (x)->getFirstChildElement()->getFirstChildElement();
        slot->setAttribute ("colour", "blue");
        slot->createNewChildElement ("NOTE");
        x.createNewChildElement ("ELSE");
    });
    // every UI property a released version can have saved, with normal, extreme and nonsense values
    for (auto* value : { "0", "1", "-1", "2", "99", "-99", "0.5", "", "text", "0,1,2", "nan" })
        expectIntact (juce::String ("UI properties all \"") + value + "\"", [&] (juce::XmlElement& x)
        {
            for (auto* k : { "scale", "analyzer", "selectedBand" }) x.getChildByName ("UI")->setAttribute (k, value);
        });

    // a parameter the state doesn't have is at its default
    {
        const juce::StringArray missing { ids::outputGain, ids::crossover (0), ids::band (1, "mix") };
        StSplitProcessor p;
        load (p, edited ([&] (juce::XmlElement& x)
        {
            auto* s = x.getChildByName ("STATE");
            for (auto& id : missing) s->removeChildElement (s->getChildByAttribute ("id", id), true);
        }));
        expectValues (p, rel, "analyzer2", "states with missing parameters: the others", missing);
        Tally t ("states with missing parameters: those at their defaults");
        for (auto& id : missing) t.isNear (p.param (id).getValue(), p.param (id).getDefaultValue(), kValueTolerance, id);
        expectChains (p, rel, saved, "states with missing parameters");
    }
    // chains: none at all, only one band, more bands than this version has
    {
        StSplitProcessor p;
        load (p, edited ([&] (juce::XmlElement& x) { x.getChildByName ("STATE")->deleteAllChildElementsWithTagName ("CHAINS"); }));
        check (p.getChains().getNumSlots (0) + p.getChains().getNumSlots (1) == 0 && p.getChains().canAdd (1), "no chains in the state: both empty and usable");
        expectValues (p, rel, "analyzer2", "no chains in the state");
    }
    {
        StSplitProcessor p;
        load (p, edited ([&] (juce::XmlElement& x) { auto* c = chainsOf (x); c->removeChildElement (c->getChildElement (1), true); }));
        check (p.getChains().getNumSlots (0) == 3 && p.getChains().getNumSlots (1) == 0 && p.getChains().canAdd (1), "only one band in the state: the other is empty and usable");
    }
    {
        StSplitProcessor p;
        load (p, edited ([&] (juce::XmlElement& x) { chainsOf (x)->createNewChildElement ("BAND")->addChildElement (new juce::XmlElement (*chainsOf (x)->getFirstChildElement()->getFirstChildElement())); }));
        expectValues (p, rel, "analyzer2", "a third band in the state");
        check (p.getChains().getNumSlots (0) == 3 && p.getChains().getNumSlots (1) == 4 && slotsIn (save (p)).size() == saved.size() + 1, "a third band in the state: kept, not used");
    }
    // broken settings of a hosted plug-in: it runs, the rest is untouched
    {
        StSplitProcessor p;
        load (p, edited ([&] (juce::XmlElement& x) { chainsOf (x)->getFirstChildElement()->getFirstChildElement()->setAttribute ("state", "12.abc"); }));
        expectValues (p, rel, "analyzer2", "broken settings of a hosted plug-in");
        check (p.getChains().getNumSlots (0) == 3 && (p.getChains().getInstance (saved[0].uid) != nullptr) == hostsAppleAus, "broken settings of a hosted plug-in: it is still there");
    }
    // not a state at all
    {
        StSplitProcessor p;
        load (p, source);
        const juce::MemoryBlock half (source.getData(), source.getSize() / 2), zeros (256, true);
        load (p, half);
        load (p, zeros);
        load (p, {});
        expectValues (p, rel, "analyzer2", "a broken state leaves the instance as it was");
        expectChains (p, rel, saved, "a broken state leaves the instance as it was");
    }
    st::pumpMessages (0.02);
}

//==============================================================================
/** Loads a session into a running instance, starts playback again and plays 96 blocks of fixed noise; the last
    4 blocks, left then right (the same steps as fixtures/capture). */
std::vector<float> render (StSplitProcessor& p, const juce::MemoryBlock& state, bool taps)
{
    juce::AudioBuffer<float> buf (2, 512);
    juce::MidiBuffer midi;
    auto silence = [&] (int blocks) { for (int i = 0; i < blocks; ++i) { buf.clear(); p.processBlock (buf, midi); } };
    p.chainInAnalyzer.setActive (taps);
    p.chainOutAnalyzer.setActive (taps);
    p.setPlayConfigDetails (2, 2, 48000.0, 512);
    p.prepareToPlay (48000.0, 512);
    silence (2);
    load (p, state);
    silence (2);
    st::pumpMessages (0.06);
    silence (14);
    p.releaseResources();
    p.prepareToPlay (48000.0, 512);
    juce::Random r (7);
    std::array<std::vector<float>, 2> out;
    for (int b = 0; b < 96; ++b)
    {
        for (int i = 0; i < 512; ++i)
            for (int c = 0; c < 2; ++c) buf.setSample (c, i, 0.4f * (r.nextFloat() - 0.5f));
        p.processBlock (buf, midi);
        if (b >= 92)
            for (int c = 0; c < 2; ++c) out[(size_t) c].insert (out[(size_t) c].end(), buf.getReadPointer (c), buf.getReadPointer (c) + 512);
    }
    out[0].insert (out[0].end(), out[1].begin(), out[1].end());
    return out[0];
}

/** The same samples come out as from the released binary. */
void testSound()
{
    std::cout << "  sound\n";
    for (auto* s : { "dense_audible", "preset_b", "chains", "chains_full", "chains_latency", "chains_bypass" })
    {
        const auto state = fixture (juce::String ("0.1.1-") + s + ".vst3.gz");
        const auto saved = slotsIn (state);
        if (! saved.empty() && ! sameAppleAus (saved))
        {
            std::cout << "    " << s << ": skipped (needs the Audio Units the reference was made with)\n";
            continue;
        }
        const auto ref = fixture (juce::String ("released-") + s + ".f32.gz");
        const auto* old = static_cast<const float*> (ref.getData());
        StSplitProcessor p, tapped;
        const auto now = render (p, state, false);
        check (now == render (tapped, state, true), juce::String (s) + " sounds the same with the Changes taps on");
        check (now.size() * sizeof (float) == ref.getSize(), juce::String (s) + " reference length");
        if (now.size() * sizeof (float) != ref.getSize()) continue;

        double peak = 0.0, diff = 0.0;
        for (size_t i = 0; i < now.size(); ++i)
        {
            peak = juce::jmax (peak, (double) std::abs (old[i]));
            diff = juce::jmax (diff, (double) std::abs (now[i] - old[i]));
        }
        // the same CPU gives the same bits; another one (SIMD width, libm) may round differently
        const double db = 20.0 * std::log10 (juce::jmax (1.0e-12, diff / juce::jmax (1.0e-9, peak)));
        std::cout << "    " << s << ": largest difference " << diff << " at peak " << peak << " (" << (diff > 0.0 ? juce::String (db, 1) + " dB" : juce::String ("bit-identical")) << ")\n";
        check (db < -90.0, juce::String (s) + " sounds as before (" + juce::String (db, 1) + " dB difference)");
        st::pumpMessages (0.01);
    }
}

/** The fixtures are public: nothing in them may tell whose computer they come from. */
void testPrivacy()
{
    Tally t ("no user folders or names in the fixtures");
    auto clean = [] (const juce::MemoryBlock& mb)
    {
        juce::String text;   // printable bytes; every other one is dropped, which also joins UTF-16
        for (size_t i = 0; i < mb.getSize(); ++i)
            if (const auto c = (unsigned char) mb[i]; c >= 32 && c < 127) text << juce::String::charToString ((juce::juce_wchar) c);
        for (auto* word : { "/Users/", "\\Users\\", "/home/", "/private/", "/var/folders", ".local", "MacBook" })
            if (text.containsIgnoreCase (word)) return false;
        return ! text.containsIgnoreCase (juce::SystemStats::getLogonName()) || juce::SystemStats::getLogonName().length() < 4;
    };
    for (int i = 0; i < StateFixtures::namedResourceListSize; ++i)
    {
        const juce::String name (StateFixtures::originalFilenames[i]);
        if (name.contains (".f32")) continue;
        const auto mb = fixture (name);
        t.add (clean (mb), name);
        for (auto& s : name.contains ("stpreset") ? slotsIn (juce::parseXML (mb.toString())->getChildByName ("STATE")) : slotsIn (mb))
            t.add (clean (decoded (s.state)), name + ", settings of " + s.name);
    }
}

#if JUCE_MAC
/** A released AU, loaded from its bundle (not the installed one). */
struct OldAu
{
    AudioUnit unit = nullptr;

    explicit OldAu (const juce::File& component)
    {
        auto* lib = dlopen (component.getChildFile ("Contents/MacOS/ST Split").getFullPathName().toRawUTF8(), RTLD_NOW | RTLD_LOCAL);
        if (lib == nullptr) return;
        const auto factory = (AudioComponentFactoryFunction) dlsym (lib, "ST_SplitAUFactory");
        if (factory == nullptr) return;
        const AudioComponentDescription d { kAudioUnitType_Effect, 'Stsp', 'StAu', 0, 0 };
        static UInt32 version = 1;   // one registration per name and version
        CFStringRef name = ("Released: ST Split " + juce::String (version)).toCFString();
        const auto c = AudioComponentRegister (&d, name, version++, factory);
        CFRelease (name);
        if (c != nullptr && AudioComponentInstanceNew (c, &unit) == noErr) AudioUnitInitialize (unit);
    }
    ~OldAu() { if (unit != nullptr) { AudioUnitUninitialize (unit); AudioComponentInstanceDispose (unit); } }

    /** Loads a state. False if that failed or if this isn't the version it should be. */
    bool load (const juce::MemoryBlock& mb, const juce::String& version) const
    {
        CFPropertyListRef info = nullptr;
        UInt32 size = sizeof (info);
        if (AudioUnitGetProperty (unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &info, &size) != noErr) return false;
        const auto own = (CFDataRef) CFDictionaryGetValue ((CFDictionaryRef) info, CFSTR ("jucePluginState"));
        const auto xml = own != nullptr ? juce::AudioProcessor::getXmlFromBinary (CFDataGetBytePtr (own), (int) CFDataGetLength (own)) : nullptr;
        const bool rightVersion = xml != nullptr && xml->getStringAttribute ("version") == version;
        CFMutableDictionaryRef d = CFDictionaryCreateMutableCopy (nullptr, 0, (CFDictionaryRef) info);
        CFDataRef data = CFDataCreate (nullptr, static_cast<const UInt8*> (mb.getData()), (CFIndex) mb.getSize());
        CFDictionarySetValue (d, CFSTR ("jucePluginState"), data);
        CFPropertyListRef edited = d;
        const auto result = AudioUnitSetProperty (unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &edited, sizeof (edited));
        CFRelease (data);
        CFRelease (d);
        CFRelease (info);
        return result == noErr && rightVersion;
    }
    juce::MemoryBlock state() const
    {
        juce::MemoryBlock mb;
        CFPropertyListRef info = nullptr;
        UInt32 size = sizeof (info);
        if (AudioUnitGetProperty (unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &info, &size) != noErr) return mb;
        if (const auto own = (CFDataRef) CFDictionaryGetValue ((CFDictionaryRef) info, CFSTR ("jucePluginState")))
            mb.append (CFDataGetBytePtr (own), (size_t) CFDataGetLength (own));
        CFRelease (info);
        return mb;
    }
    float get (const Released::Param& r) const   // normalised
    {
        AudioUnitParameterValue v = -1.0f;
        AudioUnitGetParameter (unit, r.hostId, kAudioUnitScope_Global, 0, &v);
        return r.steps > 1 ? v / (float) (r.steps - 1) : v;
    }
};

/** Going back: a session saved by this build opens in the released versions with the same values. Needs dist/. */
void testOldBinaries (const Released& rel)
{
    for (auto* v : versions)
    {
        juce::File au;
        for (auto dir = juce::File (__FILE__).getParentDirectory(); dir != dir.getParentDirectory() && ! au.exists(); dir = dir.getParentDirectory())
            if (const auto f = dir.getChildFile ("dist/ST Split " + juce::String (v) + "/ST Split.component"); f.isDirectory()) au = f;
        if (! au.exists()) { std::cout << "  new states in " << v << ": skipped (no dist/ST Split " << v << ")\n"; continue; }

        std::cout << "  new states in " << v << " (" << au.getFullPathName() << ")\n";
        OldAu old (au);
        check (old.unit != nullptr, juce::String (v) + " AU loads");
        if (old.unit == nullptr) continue;
        for (auto* s : { "dense", "chains", "chains_full", "preset_b", "sweep090", "default" })
        {
            StSplitProcessor p;
            load (p, fixture (juce::String ("0.1.1-") + s + ".vst3.gz"));
            openEditor (p);   // adds this build's own UI state
            const auto state = save (p);
            check (old.load (state, v), juce::String (v) + " takes the new " + s + " state");
            st::pumpMessages (0.15);   // it starts the hosted plug-ins
            Tally t (juce::String (v) + " reads the new " + s + " state");
            for (auto& r : rel.params)
                if (auto* q = p.apvts.getParameter (r.id)) t.isNear (old.get (r), q->getValue(), kValueTolerance, r.id);
            expectSavedChains (slotsIn (old.state()), slotsIn (state), juce::String (v) + " takes the chains of the new " + s + " state");
        }
    }
}
#endif
} // namespace

/** Returns the number of failures. Needs a ScopedJuceInitialiser_GUI. */
/** Only new instances show the "Changes" analyser: a session shows the mode it holds, or "Post" if it was saved by a
    released version without ever opening the editor. */
static void testAnalyzerMode()
{
    std::cout << "  analyser mode\n";
    using Mode = SplitDisplay::AnalyzerMode;
    auto shown = [] (StSplitProcessor& p)
    {
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        const auto mode = dynamic_cast<StSplitEditor&> (*ed).getAnalyzerMode();
        const bool taps = p.chainInAnalyzer.isActive() && p.chainOutAnalyzer.isActive(), anyTap = p.chainInAnalyzer.isActive() || p.chainOutAnalyzer.isActive();
        check (mode == Mode::changes ? taps : ! anyTap, "the chain taps run exactly while \"Changes\" shows");
        return mode;
    };

    check ((int) Mode::off == 0 && (int) Mode::post == 1 && (int) Mode::preAndPost == 2 && (int) Mode::changes == 3, "the stored numbers of the modes");
    juce::MemoryBlock fresh;
    {
        StSplitProcessor p;
        check (shown (p) == Mode::changes, "a new instance shows Changes");
        check (! p.chainInAnalyzer.isActive() && ! p.chainOutAnalyzer.isActive(), "closing the editor switches the taps off");
        fresh = save (p);
    }
    {
        StSplitProcessor p;
        load (p, fresh);
        check (shown (p) == Mode::changes, "... and again in its restored session");
    }

    int without = 0;
    for (auto* v : versions)
        for (auto* s : allStates)
        {
            const auto blob = fixture (juce::String (v) + "-" + s + ".vst3.gz");
            const auto stored = uiIn (blob, "analyzer");
            without += stored == "-" ? 1 : 0;
            StSplitProcessor p;
            load (p, blob);
            const auto expected = stored == "-" ? Mode::post : (Mode) stored.getIntValue();
            check (shown (p) == expected, juce::String (v) + " " + s + " shows the analyser mode the old version did (stored: " + stored + ")");
            check (uiIn (save (p), "analyzer") == stored, juce::String (v) + " " + s + ": looking doesn't store another mode");
        }
    check (without > 0, "some of the old sessions hold no analyser mode");

    // restored while the window is open
    {
        StSplitProcessor p;
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        auto& e = dynamic_cast<StSplitEditor&> (*ed);
        load (p, fixture ("0.1.1-analyzer2.vst3.gz"));
        e.settle();
        check (e.getAnalyzerMode() == Mode::preAndPost, "a session restored while the window is open switches the analyser");
    }
}

int runStateCompat()
{
    std::cout << std::unitbuf << "State compatibility with released versions\n";   // shown up to the end even if something crashes
    checks = failures = 0;
    const Released released;
    testPrivacy();
    testParameters (released);
    testRanges (released);
    testStates (released);
    testAnalyzerMode();
    testPresets (released);
    testOddStates (released);
    testSound();
   #if JUCE_MAC
    testOldBinaries (released);
   #endif
    std::cout << "  " << checks << " checks, " << failures << " failures\n";
    return failures;
}
