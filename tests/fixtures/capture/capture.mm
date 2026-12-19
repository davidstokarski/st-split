// Captures saved states, parameter tables, chains and reference audio from a released ST Split binary (hosted VST3 + AU).
//   CFFIXED_USER_HOME=<empty folder> capture <vst3> <au> <version> <outdir>
// The chains hold Apple's own Audio Units. They get in as a session: the slots are added to the XML of an empty one, the
// released plug-in loads it, starts the Audio Units, and what it then saves is the fixture.
// The preset states come from clicks in the 0.1.x header: a later header needs other coordinates (look at <version>-editor.png).
#import <AppKit/AppKit.h>
#include <AudioToolbox/AudioToolbox.h>
#include <dlfcn.h>
#include <objc/runtime.h>
#define JUCE_DONT_DECLARE_PROJECTINFO 1
#include <JuceHeader.h>
#pragma clang diagnostic ignored "-Wnullable-to-nonnull-conversion"
using namespace juce;

static void pump (int ms) { MessageManager::getInstance()->runDispatchLoopUntil (ms); }
static void die (const String& s) { std::cout << "ERROR " << s << std::endl; _exit (1); }

static std::unique_ptr<XmlElement> xmlOf (const MemoryBlock& mb) { return AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize()); }
static String textOf (const MemoryBlock& mb) { auto x = xmlOf (mb); return x != nullptr ? x->toString() : String(); }
static MemoryBlock edited (const MemoryBlock& mb, const std::function<void (XmlElement&)>& edit)
{
    auto x = xmlOf (mb);
    if (x == nullptr) die ("state XML");
    edit (*x);
    MemoryBlock r;
    AudioProcessor::copyXmlToBinary (*x, r);
    return r;
}

//==============================================================================
struct Host
{
    std::unique_ptr<AudioPluginInstance> p;
    juce::AudioBuffer<float> buf;
    String uid;
    PluginDescription desc;

    Host (const String& path, double sr = 48000.0)
    {
        static VST3PluginFormat fmt;
        OwnedArray<PluginDescription> d;
        fmt.findAllTypesForFile (d, path);
        if (d.isEmpty()) die ("no VST3 in " + path);
        uid = d[0]->createIdentifierString();
        desc = *d[0];
        String err;
        p = fmt.createInstanceFromDescription (*d[0], sr, 512, err);
        if (p == nullptr) die (err);
        p->prepareToPlay (sr, 512);
        buf.setSize (jmax (p->getTotalNumInputChannels(), p->getTotalNumOutputChannels()), 512);
        run (2);
    }
    ~Host() { p->releaseResources(); p = nullptr; pump (30); }
    void run (int blocks) { MidiBuffer m; for (int i = 0; i < blocks; ++i) { buf.clear(); p->processBlock (buf, m); } }
    void settle() { run (2); pump (60); run (4); pump (40); run (2); }
    void set (int i, float v) { p->getParameters()[i]->setValue (v); }
    MemoryBlock component()   // the IComponent chunk: what the DAW stores and hands back
    {
        settle();
        MemoryBlock mb; p->getStateInformation (mb);
        auto xml = xmlOf (mb);
        if (xml == nullptr) die ("host state");
        for (auto* e : xml->getChildIterator())
            if (e->hasTagName ("IComponent")) { MemoryBlock r; r.fromBase64Encoding (e->getAllSubText()); return r; }
        die ("no IComponent"); return {};
    }
    void load (const MemoryBlock& comp)
    {
        XmlElement root ("VST3PluginState");
        root.createNewChildElement ("IComponent")->addTextElement (comp.toBase64Encoding());
        MemoryBlock mb; AudioProcessor::copyXmlToBinary (root, mb);
        p->setStateInformation (mb.getData(), (int) mb.getSize());
        settle();
    }
    /** 96 blocks of fixed noise from a cold start; returns the last 4 blocks, left then right. */
    MemoryBlock render (double sr = 48000.0)
    {
        p->releaseResources(); p->prepareToPlay (sr, 512);
        Random r (7);
        std::vector<float> l, rr;
        MidiBuffer m;
        for (int b = 0; b < 96; ++b)
        {
            buf.clear();
            for (int i = 0; i < 512; ++i) { buf.setSample (0, i, 0.4f * (r.nextFloat() - 0.5f)); buf.setSample (1, i, 0.4f * (r.nextFloat() - 0.5f)); }
            p->processBlock (buf, m);
            if (b >= 92) { l.insert (l.end(), buf.getReadPointer (0), buf.getReadPointer (0) + 512); rr.insert (rr.end(), buf.getReadPointer (1), buf.getReadPointer (1) + 512); }
        }
        l.insert (l.end(), rr.begin(), rr.end());
        return { l.data(), l.size() * sizeof (float) };
    }
    std::vector<float> values() { std::vector<float> v; for (auto* q : p->getParameters()) v.push_back (q->getValue()); return v; }
};

//==============================================================================
// Apple's Audio Units, hosted here to make settings for the slots and to read back what the released plug-in saved for them

/** What ST Split's catalogue writes for an Audio Unit (Source/host/AudioUnitList.cpp). */
static PluginDescription appleAu (const String& subtype)
{
    auto code = [] (const String& s) { return (OSType) ByteOrder::bigEndianInt (s.toRawUTF8()); };
    AudioComponentDescription d { kAudioUnitType_Effect, code (subtype), kAudioUnitManufacturer_Apple, 0, 0 };
    auto c = AudioComponentFindNext (nullptr, &d);
    if (c == nullptr) die ("no Audio Unit " + subtype);
    CFStringRef cf = nullptr; AudioComponentCopyName (c, &cf);
    const auto name = String::fromCFString (cf); CFRelease (cf);
    UInt32 v = 0; AudioComponentGetVersion (c, &v);
    PluginDescription r;
    r.name = r.descriptiveName = name.fromFirstOccurrenceOf (":", false, false).trim();
    r.manufacturerName = name.upToFirstOccurrenceOf (":", false, false).trim();
    r.version << (int) (v >> 16) << "." << (int) ((v >> 8) & 0xff) << "." << (int) (v & 0xff);
    r.pluginFormatName = "AudioUnit";
    r.category = "Effect";
    r.numInputChannels = r.numOutputChannels = 2;
    r.fileOrIdentifier = "AudioUnit:Effects/aufx," + subtype + ",appl";
    r.uniqueId = r.deprecatedUid = ((int) d.componentType) ^ ((int) d.componentSubType) ^ ((int) d.componentManufacturer);
    return r;
}

static std::unique_ptr<AudioPluginInstance> startAu (const PluginDescription& d)
{
    static AudioUnitPluginFormat fmt;
    String err;
    auto p = fmt.createInstanceFromDescription (d, 48000.0, 512, err);
    if (p == nullptr) die (d.name + ": " + err);
    return p;
}

static String nextUid()   // like the plug-in's own, but the same in every run
{
    static int n = 0;
    Random r (77000 + n++);
    uint8 b[16]; for (auto& x : b) x = (uint8) r.nextInt (256);
    return Uuid (b).toString();
}

struct Slot
{
    PluginDescription desc;
    bool bypassed = false, missing = false;
    int seed = 1;               // 0: as it comes, without any saved settings
    float spread = 0.5f;        // how far the settings move from the defaults
    String uid = nextUid();
    std::vector<float> values;  // normalised, as set
};

static std::unique_ptr<XmlElement> slotXml (Slot& s)
{
    auto e = std::make_unique<XmlElement> ("SLOT");
    e->setAttribute ("uid", s.uid);
    e->setAttribute ("bypass", s.bypassed ? 1 : 0);
    if (s.missing)
    {
        const String text ("settings of a plug-in that is not there");
        e->setAttribute ("state", MemoryBlock (text.toRawUTF8(), text.getNumBytesAsUTF8()).toBase64Encoding());
    }
    else if (s.seed != 0)
    {
        auto p = startAu (s.desc);
        Random r (s.seed);
        for (auto* q : p->getParameters())
            q->setValue (jlimit (0.0f, 1.0f, q->getValue() + s.spread * (r.nextFloat() - 0.5f)));
        pump (30);
        for (auto* q : p->getParameters()) s.values.push_back (q->getValue());
        MemoryBlock mb; p->getStateInformation (mb);
        e->setAttribute ("state", mb.toBase64Encoding());
    }
    e->addChildElement (s.desc.createXml().release());
    return e;
}

static Slot au (const String& subtype, int seed, bool bypassed = false, float spread = 0.5f)
{
    Slot s; s.desc = appleAu (subtype); s.seed = seed; s.bypassed = bypassed; s.spread = spread; return s;
}
static Slot missingSlot (const String& format)
{
    Slot s;
    s.missing = true;
    s.desc.name = s.desc.descriptiveName = format == "VST3" ? "Lost Reverb" : "Vintage Comp";
    s.desc.manufacturerName = "Nowhere Audio";
    s.desc.version = "1.2.3";
    s.desc.pluginFormatName = format;
    s.desc.category = "Effect";
    s.desc.fileOrIdentifier = format == "VST3" ? "/Library/Audio/Plug-Ins/VST3/Nowhere Lost Reverb.vst3" : "AudioUnit:Effects/aufx,zzzz,Nowh";
    s.desc.uniqueId = s.desc.deprecatedUid = 0x1234567;
    s.desc.numInputChannels = s.desc.numOutputChannels = 2;
    return s;
}
using Chain = std::vector<Slot>;

static MemoryBlock withChains (const MemoryBlock& state, Chain& low, Chain& high)
{
    return edited (state, [&] (XmlElement& x)
    {
        auto* st = x.getChildByName ("STATE");
        if (st == nullptr) die ("no STATE");
        st->deleteAllChildElementsWithTagName ("CHAINS");
        auto* chains = st->createNewChildElement ("CHAINS");
        for (auto* c : { &low, &high })
        {
            auto* band = chains->createNewChildElement ("BAND");
            for (auto& s : *c) band->addChildElement (slotXml (s).release());
        }
    });
}

//==============================================================================
static AudioComponent registerAu (const String& path)
{
    auto* h = dlopen ((path + "/Contents/MacOS/ST Split").toRawUTF8(), RTLD_NOW | RTLD_LOCAL);
    if (h == nullptr) die (dlerror());
    auto f = (AudioComponentFactoryFunction) dlsym (h, "ST_SplitAUFactory");
    AudioComponentDescription d { kAudioUnitType_Effect, 'Stsp', 'StAu', 0, 0 };
    return AudioComponentRegister (&d, CFSTR ("Compat: ST Split"), 0x7fff0000, f);
}
struct Au
{
    AudioUnit u = nullptr;
    Au (AudioComponent c)
    {
        if (AudioComponentInstanceNew (c, &u) != noErr) die ("AU new");
        Float64 sr = 48000.0; AudioUnitSetProperty (u, kAudioUnitProperty_SampleRate, kAudioUnitScope_Output, 0, &sr, sizeof sr);
        AudioUnitInitialize (u);
    }
    ~Au() { AudioUnitUninitialize (u); AudioComponentInstanceDispose (u); pump (30); }
    NSMutableDictionary* info()
    {
        CFPropertyListRef pl = nullptr; UInt32 sz = sizeof pl;
        if (AudioUnitGetProperty (u, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &pl, &sz) != noErr) die ("ClassInfo");
        return [(__bridge NSDictionary*) pl mutableCopy];
    }
    MemoryBlock state() { NSData* d = info()[@"jucePluginState"]; return { d.bytes, d.length }; }
    void load (const MemoryBlock& mb)
    {
        auto* i = info(); i[@"jucePluginState"] = [NSData dataWithBytes: mb.getData() length: mb.getSize()];
        CFPropertyListRef pl = (__bridge CFPropertyListRef) i;
        if (AudioUnitSetProperty (u, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &pl, sizeof pl) != noErr) die ("set ClassInfo");
        pump (150);
    }
    float get (UInt32 id) { float v = -99; AudioUnitGetParameter (u, id, kAudioUnitScope_Global, 0, &v); return v; }
    std::vector<AudioUnitParameterID> list()
    {
        UInt32 size = 0; AudioUnitGetPropertyInfo (u, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0, &size, nullptr);
        std::vector<AudioUnitParameterID> ids (size / 4);
        AudioUnitGetProperty (u, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0, ids.data(), &size);
        return ids;
    }
};

static void write (const File& f, const MemoryBlock& mb)
{
    f.deleteFile(); FileOutputStream o (f); GZIPCompressorOutputStream z (o, 9, GZIPCompressorOutputStream::windowBitsGZIP); z.write (mb.getData(), mb.getSize()); z.flush();
}
static String csv (const String& s) { return "\"" + s.replace ("\"", "\"\"") + "\""; }

//==============================================================================
static NSView* pluginView (NSView* v)   // deepest JUCE view inside the host window
{
    NSView* best = nil;
    for (NSView* s in v.subviews) if (NSView* r = pluginView (s)) best = r;
    if (best != nil) return best;
    return [NSStringFromClass ([v class]) hasPrefix: @"JUCEView"] ? v : nil;
}
// the editor window stays off screen: tell JUCE's hit test that it is the one under the pointer
static NSInteger theWindow = 0;
static NSInteger windowAtPoint (id, SEL, NSPoint, NSInteger) { return theWindow; }
static void click (NSView* v, float x, float y)
{
    NSPoint p = NSMakePoint (x, y);
    if (! v.isFlipped) p.y = v.bounds.size.height - p.y;
    p = [v convertPoint: p toView: nil];
    auto ev = [&] (NSEventType t, int n) { return [NSEvent mouseEventWithType: t location: p modifierFlags: 0 timestamp: [[NSProcessInfo processInfo] systemUptime]
                                                  windowNumber: v.window.windowNumber context: nil eventNumber: 0 clickCount: n pressure: 1.0f]; };
    [v mouseMoved: ev (NSEventTypeMouseMoved, 0)]; pump (60);
    [v mouseDown: ev (NSEventTypeLeftMouseDown, 1)]; pump (60);
    [v mouseUp: ev (NSEventTypeLeftMouseUp, 1)]; pump (250);
}

struct Editor
{
    std::unique_ptr<AudioProcessorEditor> ed;
    NSView* v = nil;
    Editor (Host& h) : ed (h.p->createEditorIfNeeded())
    {
        ed->setTopLeftPosition (-4000, 100);
        ed->addToDesktop (ComponentPeer::windowIsTemporary);
        ed->setVisible (true);
        pump (800);
        v = pluginView ((__bridge NSView*) ed->getPeer()->getNativeHandle());
        if (v == nil) die ("no editor view");
        theWindow = v.window.windowNumber;
    }
    void picture (const File& f)
    {
        if (auto* rep = [v bitmapImageRepForCachingDisplayInRect: v.bounds])
        {
            [v cacheDisplayInRect: v.bounds toBitmapImageRep: rep];
            [[rep representationUsingType: NSBitmapImageFileTypePNG properties: @{}]
                writeToFile: [NSString stringWithUTF8String: f.getFullPathName().toRawUTF8()] atomically: YES];
        }
    }
};

int main (int argc, char** argv)
{
    if (argc < 5) die ("usage");
    ScopedJuceInitialiser_GUI gui;
    Process::setDockIconVisible (false);
    const String vst3 (argv[1]), auPath (argv[2]), ver (argv[3]);
    const File out { String (argv[4]) };
    out.createDirectory();
    if (SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty()) die ("set CFFIXED_USER_HOME to an empty folder (this tool saves a user preset)");
    method_setImplementation (class_getClassMethod ([NSWindow class], @selector (windowNumberAtPoint:belowWindowWithWindowNumber:)), (IMP) windowAtPoint);

    auto h = std::make_unique<Host> (vst3);
    auto params = h->p->getParameters();
    const int n = params.size();   // the last one is the VST3 wrapper's own bypass
    const auto defaults = h->values();
    std::cout << h->uid << " v" << h->desc.version << " params " << n << " latency " << h->p->getLatencySamples()
              << " in/out " << h->p->getTotalNumInputChannels() << "/" << h->p->getTotalNumOutputChannels() << std::endl;
    if (h->desc.version != ver) die ("this is not version " + ver);

    StringArray names; for (auto* q : params) names.add (q->getName (200));
    std::cout << "  " << names.joinIntoString (" | ") << std::endl;
    auto idx = [&] (const String& nm) { const int i = names.indexOf (nm); if (i < 0) die ("no param " + nm); return i; };
    auto fresh = [&] { h = nullptr; h = std::make_unique<Host> (vst3); params = h->p->getParameters(); };
    auto setText = [&] (const String& nm, const String& t) { const int i = idx (nm); h->set (i, params[i]->getValueForText (t)); };
    auto steps = [&] (int i) { return params[i]->getNumSteps() < 1000 ? params[i]->getNumSteps() : 0; };

    const float pts[] = { 0.0f, 0.1f, 0.25f, 0.5f, 0.75f, 0.9f, 1.0f };
    std::vector<std::pair<String, MemoryBlock>> states;
    std::map<String, std::vector<Slot>> slotsOf;   // state -> its slots, both bands
    const auto empty = h->component();
    states.push_back ({ "default", empty });

    // every parameter away from its default
    auto dense = [&] (int seed)
    {
        Random r (seed);
        for (int i = 0; i < n - 1; ++i)
        {
            const int s = steps (i);
            float v;
            if (s > 1)
            {
                const int def = roundToInt (defaults[(size_t) i] * (float) (s - 1));
                int k = r.nextInt (s - 1); if (k >= def) ++k;      // any step but the default
                v = (float) k / (float) (s - 1);
            }
            else
                do v = r.nextFloat(); while (std::abs (v - defaults[(size_t) i]) < 0.02f);
            h->set (i, v);
        }
    };
    dense (20261); states.push_back ({ "dense", h->component() });
    dense (20262);
    for (auto* s : { "Low Mute", "High Mute", "Low Solo", "High Solo", "Low Bypass", "High Bypass" }) h->set (idx (s), 0.0f);
    h->set (idx ("Split Slope"), 1.0f);
    h->set (idx ("Split 1 Frequency"), 0.47f);
    states.push_back ({ "dense_audible", h->component() });

    // chains of Apple's Audio Units
    auto chains = [&] (const String& name, Chain low, Chain high, const std::vector<std::pair<String, String>>& settings)
    {
        fresh();
        h->load (withChains (empty, low, high));
        for (auto& [p, t] : settings) setText (p, t);
        pump (300);
        states.push_back ({ name, h->component() });
        auto& all = slotsOf[name];
        for (auto* c : { &low, &high }) for (auto& s : *c) all.push_back (s);
    };
    chains ("chains", { au ("nbeq", 11), au ("lmtr", 12), au ("dely", 13, true) },
                      { au ("dist", 14, false, 0.2f), missingSlot ("AudioUnit"), au ("lpas", 15), missingSlot ("VST3") },
            { { "Split 1 Frequency", "320" }, { "Low Mix", "60" }, { "High Mix", "80" }, { "Mix", "85" }, { "Low Level", "-2" }, { "High Level", "1.5" },
              { "Input", "1" }, { "Output", "-1" } });
    chains ("chains_full", { au ("hpas", 21, false, 0.1f), au ("hshf", 22), au ("lshf", 23), au ("pmeq", 24), au ("bpas", 25, true), au ("nbeq", 0), au ("mcmp", 26, false, 0.3f), au ("pmeq", 27) }, {},
            { { "Split 1 Frequency", "2500" }, { "Split Slope", "48 dB/oct" } });
    chains ("chains_latency", { au ("lmtr", 31) }, { au ("lmtr", 32), au ("dely", 33, false, 0.3f), au ("lmtr", 34) },
            { { "Split 1 Frequency", "700" }, { "Low Mix", "50" }, { "High Level", "-3" } });
    chains ("chains_bypass", { au ("lmtr", 41), au ("lmtr", 42) }, { au ("dist", 43, false, 0.2f), au ("lmtr", 44, true) },
            { { "Low Level", "-6" }, { "High Solo", "Off" } });
    h->set (idx ("Low Bypass"), 1.0f); h->set (idx ("High Mute"), 1.0f);
    states.back().second = h->component();

    // sessions saved after the editor was open (it stores its view settings), one per analyser mode
    const auto session = states[3].second;
    for (int mode = 0; mode < 3; ++mode)
    {
        fresh();
        h->load (edited (session, [&] (XmlElement& x)
        {
            auto* ui = x.getChildByName ("UI");
            if (ui == nullptr) ui = x.createNewChildElement ("UI");
            ui->setAttribute ("analyzer", mode);
            ui->setAttribute ("selectedBand", mode == 0 ? 0 : 1);
        }));
        {
            Editor e (*h);
            h->run (8); pump (200);
            if (mode == 2) e.picture (out.getChildFile (ver + "-editor.png"));
        }
        const auto name = "analyzer" + String (mode);
        states.push_back ({ name, h->component() });
        slotsOf[name] = slotsOf["chains"];
        std::cout << "  " << name << ": " << textOf (states.back().second).fromFirstOccurrenceOf ("<UI", true, false).upToFirstOccurrenceOf (">", true, false) << std::endl;
    }

    // factory preset, A / B, "Save" through the real editor (header buttons clicked)
    auto progName = [&] { return textOf (h->component()).fromFirstOccurrenceOf ("stPresetName=", false, false).upToFirstOccurrenceOf (">", false, false); };
    const float y = 22.0f, left = 520.0f - 300.0f;
    const float abX = left + 30 + 6 + 30 + 24 + 19, copyX = left + 90 + 38 + 6 + 22, saveX = left + 600 - 22, nextX = left + 600 - 44 - 10 - 12;
    fresh();
    {
        Editor e (*h);
        std::cout << "editor " << e.v.bounds.size.width << "x" << e.v.bounds.size.height << std::endl;
        for (int i = 0; i < 4; ++i) click (e.v, nextX, y);
        std::cout << "  after next x4: " << progName() << std::endl;
        click (e.v, copyX, y);                      // A -> B
        click (e.v, abX, y);                        // B
        h->set (idx ("Low Level"), 0.61f); h->set (idx ("Output"), 0.47f); h->settle();
        click (e.v, abX, y); const auto aState = h->component();   // A
        click (e.v, abX, y); const auto bState = h->component();   // B again
        std::cout << "  A/B differ: " << (aState != bState) << std::endl;
        if (aState == bState || ! progName().contains ("Sub Split 120 Hz")) die ("the header clicks missed");
        states.push_back ({ "preset_a", aState });
        states.push_back ({ "preset_b", bState });
    }
    // a user preset holding the chains (the name in the prompt is the session's preset name)
    fresh();
    h->load (edited (session, [] (XmlElement& x) { x.getChildByName ("STATE")->setAttribute ("stPresetName", "Chain Preset"); }));
    {
        Editor e (*h);
        click (e.v, saveX, y); pump (300);
        e.picture (out.getChildFile (ver + "-prompt.png"));
        click (e.v, 520.0f + 180 - 20 - 48, 345.0f - 82 + 20 + 34 + 36 + 18 + 15); pump (300);
    }
    states.push_back ({ "preset_saved", h->component() });
    slotsOf["preset_saved"] = slotsOf["chains"];
    auto saved = File::getSpecialLocation (File::userHomeDirectory).findChildFiles (File::findFiles, true, "*.stpreset");
    if (saved.size() != 1 || saved[0].getFileNameWithoutExtension() != "Chain Preset") die ("no user preset saved");
    { MemoryBlock mb; saved[0].loadFileAsData (mb); write (out.getChildFile (ver + "-user.stpreset.gz"), mb); saved[0].deleteFile(); }

    // the whole range: every parameter at fixed normalised points
    fresh();
    for (float pt : pts)
    {
        for (int i = 0; i < n - 1; ++i) h->set (i, pt);
        states.push_back ({ "sweep" + String (roundToInt (pt * 100.0f)).paddedLeft ('0', 3), h->component() });
    }

    // the Audio Units' settings in what the released plug-in saved: the ones that were put in?
    String hosted ("state,uid,file,index,name,value\n");
    for (auto& [name, all] : slotsOf)
    {
        MemoryBlock mb;
        for (auto& s : states) if (s.first == name) mb = s.second;
        auto x = xmlOf (mb);
        std::map<String, XmlElement*> byUid;
        for (auto* b : x->getChildByName ("STATE")->getChildByName ("CHAINS")->getChildIterator())
            for (auto* s : b->getChildIterator()) byUid[s->getStringAttribute ("uid")] = s;
        if (byUid.size() != all.size()) die (name + ": slots lost");
        for (auto& s : all)
        {
            if (s.missing) continue;
            MemoryBlock st;
            if (! st.fromBase64Encoding (byUid[s.uid]->getStringAttribute ("state"))) die (name + ": no settings saved for " + s.desc.name);
            auto p = startAu (s.desc);
            p->setStateInformation (st.getData(), (int) st.getSize());
            pump (20);
            int bad = 0;
            for (int i = 0; i < p->getParameters().size(); ++i)
            {
                auto* q = p->getParameters()[i];
                if (! s.values.empty() && std::abs (q->getValue() - s.values[(size_t) i]) > 1.0e-4f) ++bad;
                if (name.startsWith ("chains")) hosted << name << "," << s.uid << "," << csv (s.desc.fileOrIdentifier) << "," << i << "," << csv (q->getName (200)) << "," << String (q->getValue(), 9) << "\n";
            }
            std::cout << "  " << name << " " << s.desc.name << ": " << p->getParameters().size() << " parameters, " << bad << " not as set" << std::endl;
        }
    }
    out.getChildFile (ver + "-hosted.csv").replaceWithText (hosted, false, false, "\n");

    // AU: what the same version exposes to Logic
    auto comp = registerAu (auPath);
    auto a = std::make_unique<Au> (comp);
    const auto auList = a->list();
    std::cout << "AU params " << auList.size() << std::endl;
    std::map<String, String> idOfHash;
    const auto emptyXml = xmlOf (empty);
    for (auto* e : emptyXml->getChildByName ("STATE")->getChildWithTagNameIterator ("PARAM"))
        idOfHash[String ((uint32) (e->getStringAttribute ("id").hashCode() & 0x7fffffff))] = e->getStringAttribute ("id");
    StringArray hostIds; for (auto* q : params) hostIds.add (dynamic_cast<HostedAudioProcessorParameter*> (q)->getParameterID());

    // what the old plug-in itself reads back from each state, in a fresh instance (VST3 and AU must agree)
    std::vector<std::vector<float>> reload; std::vector<int> latency;
    for (auto& [name, mb] : states)
    {
        Host f (vst3); f.load (mb); f.settle();
        reload.push_back (f.values()); latency.push_back (f.p->getLatencySamples());
        Au g (comp); g.load (mb);
        if (name == "dense_audible" || name.startsWith ("chains") || name == "preset_b")
        {
            const auto r1 = f.render(), r2 = f.render();
            const auto range = FloatVectorOperations::findMinAndMax ((const float*) r1.getData(), 4096);
            std::cout << "  render " << name << " repeatable " << (r1 == r2) << " range " << range.getStart() << ".." << range.getEnd() << std::endl;
            write (out.getChildFile (ver + "-" + name + ".f32.gz"), r1);
        }
        int bad = 0; double worst = 0;
        for (int i = 0; i < n - 1; ++i)
        {
            const int s = steps (i);
            const float av = g.get ((UInt32) hostIds[i].getLargeIntValue()) / (s > 1 ? (float) (s - 1) : 1.0f);
            const double d = std::abs (av - reload.back()[(size_t) i]); worst = jmax (worst, d); if (d > 1.0e-6) ++bad;
        }
        const auto auState = g.state();
        std::cout << "  " << name << ": " << mb.getSize() << " bytes, latency " << latency.back() << ", AU vs VST3 " << bad << " differ (max " << worst << "), re-saved identical "
                  << (textOf (f.component()) == textOf (mb)) << std::endl;
        write (out.getChildFile (ver + "-" + name + ".vst3.gz"), mb);
        if (name == "dense" || name == "default" || name == "chains") write (out.getChildFile (ver + "-" + name + ".au.gz"), auState);
    }

    // table
    String t;
    t << "index,vst3_id,param_id,name,default,steps,label,automatable";
    for (float pt : pts) t << ",text_" << String (roundToInt (pt * 100.0f));
    for (auto& s : states) t << "," << s.first;
    t << ",choices\n";
    for (int i = 0; i < n; ++i)
    {
        auto* q = params[i];
        t << i << "," << hostIds[i] << "," << (idOfHash.count (hostIds[i]) ? idOfHash[hostIds[i]] : String ("-")) << "," << csv (q->getName (200)) << "," << String (q->getDefaultValue(), 9) << "," << steps (i)
          << "," << csv (q->getLabel()) << "," << (q->isAutomatable() ? 1 : 0);
        for (float pt : pts) t << "," << csv (q->getText (pt, 200));
        for (auto& v : reload) t << "," << String (v[(size_t) i], 9);
        StringArray choices;
        for (int k = 0; k < steps (i); ++k) choices.add (q->getText ((float) k / (float) (steps (i) - 1), 200));
        t << "," << csv (choices.joinIntoString ("|"));
        t << "\n";
    }
    out.getChildFile (ver + "-params.csv").replaceWithText (t, false, false, "\n");
    String m;
    for (size_t i = 0; i < states.size(); ++i) m << "latency_" << states[i].first << "," << latency[i] << "\n";
    m << "au_parameter_list";
    for (auto id : auList) m << "," << String ((uint32) id);
    m << "\n";
    out.getChildFile (ver + "-host.csv").replaceWithText (m, false, false, "\n");
    std::cout << "done" << std::endl;
    a = nullptr; h = nullptr;
    _exit (0);
}
