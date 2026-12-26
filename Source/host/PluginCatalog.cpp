#include "PluginCatalog.h"

#include <mutex>
#include <optional>

namespace stsplit
{

namespace
{
    juce::File& scannerOverride()
    {
        static juce::File f;
        return f;
    }

    std::optional<juce::FileSearchPath>& searchPathOverride()
    {
        static std::optional<juce::FileSearchPath> p;
        return p;
    }

    juce::File& dataDirectoryOverride()
    {
        static juce::File f;
        return f;
    }

    struct HelperRun
    {
        enum class End { exited, notStarted, cancelled, hung } end;
        juce::uint32 exitCode = 0;
    };

    /** Runs the helper and waits for it, at most scanTimeoutSeconds. */
    HelperRun runHelper (const juce::StringArray& arguments, const std::function<bool()>& shouldCancel)
    {
        juce::StringArray command (PluginCatalog::getScannerExecutable().getFullPathName());
        command.addArray (arguments);
        juce::ChildProcess child;
        if (! child.start (command, 0)) return { HelperRun::End::notStarted };

        const auto started = juce::Time::getMillisecondCounter();
        while (child.isRunning())
        {
            const bool cancel = shouldCancel();
            if (cancel || juce::Time::getMillisecondCounter() - started > (juce::uint32) PluginCatalog::scanTimeoutSeconds * 1000u)
            {
                child.kill();
                return { cancel ? HelperRun::End::cancelled : HelperRun::End::hung };
            }
            juce::Thread::sleep (15);
        }
        return { HelperRun::End::exited, child.getExitCode() };
    }

    /** Opens each VST3 bundle in the "ST Split Scanner" helper process (see scanner/Main.cpp). */
    struct OutOfProcessScanner : juce::KnownPluginList::CustomScanner
    {
        explicit OutOfProcessScanner (std::function<void (const juce::String&)> f) : onNotOpened (std::move (f)) {}
        const std::function<void (const juce::String&)> onNotOpened;

        bool findPluginTypesFor (juce::AudioPluginFormat& format, juce::OwnedArray<juce::PluginDescription>& result,
                                 const juce::String& fileOrIdentifier) override
        {
            auto wasNotOpened = [&]   // says nothing about the bundle: don't mark it as broken, look at it next time
            {
                if (onNotOpened) onNotOpened (fileOrIdentifier);
                return true;
            };
            if (format.getName() != "VST3" || ! PluginCatalog::getScannerExecutable().existsAsFile())
                return wasNotOpened();

            juce::TemporaryFile out (".xml");
            // (JUCE's shouldExit() only knows thread pool jobs; the catalogue scans on a thread of its own)
            const auto run = runHelper ({ "--vst3", fileOrIdentifier, "--out", out.getFile().getFullPathName() },
                                        [this] { return shouldExit() || juce::Thread::currentThreadShouldExit(); });
            if (run.end == HelperRun::End::notStarted || run.end == HelperRun::End::cancelled)
                return wasNotOpened();
            if (run.end == HelperRun::End::hung || (run.exitCode != 0 && run.exitCode != 2))
                return false;      // hung, crashed or couldn't report: skip it from now on

            const auto xml = juce::XmlDocument::parse (out.getFile());
            if (xml == nullptr) return false;   // off Windows JUCE reports exit code 0 for a process that crashed
            for (auto* e : xml->getChildIterator())
            {
                auto d = std::make_unique<juce::PluginDescription>();
                if (d->loadFromXml (*e)) result.add (d.release());
            }
            return true;
        }
    };
}

juce::File PluginCatalog::getScannerExecutable()
{
    if (scannerOverride() != juce::File()) return scannerOverride();
    static const auto installFolders = juce::VST3PluginFormat().getDefaultLocationsToSearch();
    return getScannerFor (juce::File::getSpecialLocation (juce::File::currentExecutableFile), installFolders);
}

PluginCatalog::ScannerState PluginCatalog::getScannerState() const
{
    const auto state = getScannerStateFor (juce::File::getSpecialLocation (juce::File::currentExecutableFile), getScannerExecutable());
    return state == ScannerState::ready && scannerBlocked ? ScannerState::blocked : state;
}

PluginCatalog::ScannerState PluginCatalog::getScannerStateFor (const juce::File& binary, const juce::File& scanner)
{
    if (scanner.existsAsFile()) return ScannerState::ready;
    // <name>.vst3/Contents/x86_64-win/<name>.vst3: on Windows the file has the name of the folder, and gets copied for it.
    const bool inBundle = binary.getParentDirectory().getParentDirectory().getFileName() == "Contents";
    return binary.hasFileExtension ("vst3") && ! inBundle ? ScannerState::binaryOnly : ScannerState::missing;
}

juce::File PluginCatalog::getScannerFor (const juce::File& binary, const juce::FileSearchPath& installFolders)
{
   #if JUCE_WINDOWS
    const juce::String name ("ST Split Scanner.exe");
   #else
    const juce::String name ("ST Split Scanner");
   #endif
   #if ! JUCE_MAC
    // The standalone program is a single file there, not a bundle: its Helpers folder is next to it.
    if (const auto beside = binary.getSiblingFile ("Helpers").getChildFile (name); beside.existsAsFile()) return beside;
   #endif
    // <bundle>/Contents/<MacOS | x86_64-win | x86_64-linux>/<binary>  ->  <bundle>/Contents/Helpers/<scanner>
    const auto own = binary.getParentDirectory().getParentDirectory().getChildFile ("Helpers").getChildFile (name);
    if (! own.existsAsFile())
        for (int i = 0; i < installFolders.getNumPaths(); ++i)
            if (const auto f = installFolders[i].getChildFile ("ST Split.vst3/Contents/Helpers").getChildFile (name); f.existsAsFile()) return f;
    return own;
}

std::unique_ptr<juce::KnownPluginList::CustomScanner> PluginCatalog::makeOutOfProcessScanner (std::function<void (const juce::String&)> onNotOpened)
{
    return std::make_unique<OutOfProcessScanner> (std::move (onNotOpened));
}

void PluginCatalog::setScannerExecutable (const juce::File& f)
{
    scannerOverride() = f;
}

void PluginCatalog::setSearchPath (const juce::FileSearchPath& path)
{
    searchPathOverride() = path;
}

void PluginCatalog::setDataDirectory (const juce::File& f)
{
    dataDirectoryOverride() = f;
}

PluginCatalog::PluginCatalog() : juce::Thread ("ST Split plug-in scan")
{
    juce::addDefaultFormatsToManager (formats);
    getDataDirectory().createDirectory();
    // Left by builds that scanned inside the host (it may name a bundle that only crashed because of that).
    getDataDirectory().getChildFile ("VST3 Scan In Progress.txt").deleteFile();
    vst3List.setCustomScanner (makeOutOfProcessScanner ([this] (const juce::String& bundle) { notOpened.add (bundle); }));

    if (auto xml = juce::XmlDocument::parse (vst3CacheFile()))
        vst3List.recreateFromXml (*xml);
    // ST plug-ins scanned before the rename to Stokarski Studios: forget them so the next scan lists the new name
    for (const auto& d : vst3List.getTypes())
        if (d.manufacturerName == st::kLegacyCompanyName) vst3List.removeType (d);
    loadSettings();

    audioUnits = listAudioUnitEffects();
}

PluginCatalog::~PluginCatalog()
{
    stopThread (4000);
}

juce::File PluginCatalog::getDataDirectory()
{
    if (dataDirectoryOverride() != juce::File()) return dataDirectoryOverride();
    const auto support = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                       #if JUCE_MAC
                        .getChildFile ("Application Support")
                       #endif
                        ;
    const auto dir = support.getChildFile (st::kCompanyName).getChildFile ("ST Split");
    static std::once_flag moved;   // the cache from before the rename to Stokarski Studios
    std::call_once (moved, [&] { st::adoptLegacyFolder (dir, support.getChildFile (st::kLegacyCompanyName).getChildFile ("ST Split")); });
    return dir;
}

bool PluginCatalog::isSelf (const juce::PluginDescription& d)
{
    return d.name.equalsIgnoreCase ("ST Split")
        && (d.manufacturerName.equalsIgnoreCase (st::kCompanyName) || d.manufacturerName.equalsIgnoreCase (st::kLegacyCompanyName));
}

juce::String PluginCatalog::shortFormatName (const juce::PluginDescription& d)
{
    return d.pluginFormatName == "AudioUnit" ? juce::String ("AU") : d.pluginFormatName;
}

std::vector<juce::PluginDescription> PluginCatalog::getEffects() const
{
    std::vector<juce::PluginDescription> all;
    for (auto& d : audioUnits)
        if (! isSelf (d)) all.push_back (d);
    for (auto& d : vst3List.getTypes())
        if (! d.isInstrument && ! isSelf (d)) all.push_back (d);

    auto key = [] (const juce::PluginDescription& d) { return d.manufacturerName.toLowerCase().trim() + "\n" + d.name.toLowerCase().trim(); };

    if (preference != FormatPreference::both)
    {
        const auto preferred = preference == FormatPreference::audioUnit ? juce::String ("AudioUnit") : juce::String ("VST3");
        std::map<juce::String, size_t> best;
        for (size_t i = 0; i < all.size(); ++i)
        {
            auto [it, inserted] = best.emplace (key (all[i]), i);
            if (! inserted && all[i].pluginFormatName == preferred && all[it->second].pluginFormatName != preferred)
                it->second = i;
        }
        std::vector<juce::PluginDescription> unique;
        for (auto& [k, i] : best) unique.push_back (all[i]);
        all = std::move (unique);
    }

    std::sort (all.begin(), all.end(), [] (const auto& a, const auto& b)
    {
        const int m = a.manufacturerName.compareIgnoreCase (b.manufacturerName);
        if (m != 0) return m < 0;
        const int n = a.name.compareNatural (b.name);
        return n != 0 ? n < 0 : a.pluginFormatName < b.pluginFormatName;
    });
    return all;
}

void PluginCatalog::refresh()
{
    refreshedOnce = true;
    audioUnits = listAudioUnitEffects();
    if (! isThreadRunning())
        startThread (juce::Thread::Priority::low);
    sendChangeMessage();
}

void PluginCatalog::rescanAll()
{
    stopThread (4000);
    vst3List.clear();
    vst3List.clearBlacklistedFiles();
    vst3CacheFile().deleteFile();
    refresh();
}

juce::String PluginCatalog::getScanProgress() const
{
    const juce::ScopedLock sl (progressLock);
    return progress;
}

juce::StringArray PluginCatalog::getSkippedFiles() const
{
    return vst3List.getBlacklistedFiles();
}

void PluginCatalog::run()
{
    juce::AudioPluginFormat* vst3 = nullptr;
    for (auto* f : formats.getFormats())
        if (f->getName() == "VST3") vst3 = f;
    if (vst3 == nullptr) return;
    notOpened.clear();

    // Never open VST3s inside the host: no helper, no scan. One that can't run (blocked by antivirus software or a
    // company's rules) must not count as every plug-in crashing, so it is started without work first: exit code 1.
    if (getScannerExecutable().existsAsFile())
    {
        const auto trial = runHelper ({}, [this] { return threadShouldExit(); });
        if (trial.end == HelperRun::End::cancelled) return;
        scannerBlocked = trial.end != HelperRun::End::exited || trial.exitCode != 1;
    }
    if (getScannerState() != ScannerState::ready)
    {
        sendChangeMessage();
        return;
    }

    {
        // Incremental: unchanged bundles already in the list are not opened again.
        juce::PluginDirectoryScanner scanner (vst3List, *vst3, searchPathOverride().value_or (vst3->getDefaultLocationsToSearch()), true,
                                              deadMansPedalFile(), false);
        juce::String name;
        for (;;)
        {
            if (threadShouldExit()) break;
            {
                const juce::ScopedLock sl (progressLock);
                progress = juce::File::createFileWithoutCheckingPath (scanner.getNextPluginFileThatWillBeScanned())
                               .getFileNameWithoutExtension();
            }
            if (! scanner.scanNextFile (true, name)) break;
            sendChangeMessage();
        }
        for (auto& f : scanner.getFailedFiles())   // nothing usable inside: don't open it every time
            if (! notOpened.contains (f)) vst3List.addToBlacklist (f);
    }

    // Drop entries whose bundle disappeared.
    for (auto& d : vst3List.getTypes())
        if (! juce::File::createFileWithoutCheckingPath (d.fileOrIdentifier).exists())
            vst3List.removeType (d);

    if (auto xml = vst3List.createXml())
        xml->writeTo (vst3CacheFile());

    {
        const juce::ScopedLock sl (progressLock);
        progress = {};
    }
    sendChangeMessage();
}

void PluginCatalog::noteUsed (const juce::PluginDescription& d)
{
    const auto id = d.createIdentifierString();
    recent.removeString (id);
    recent.insert (0, id);
    while (recent.size() > 10) recent.remove (recent.size() - 1);
    saveSettings();
}

std::vector<juce::PluginDescription> PluginCatalog::getRecent() const
{
    std::vector<juce::PluginDescription> result;
    const auto effects = getEffects();
    for (auto& id : recent)
        for (auto& d : effects)
            if (d.createIdentifierString() == id) { result.push_back (d); break; }
    return result;
}

void PluginCatalog::setPreference (FormatPreference p)
{
    preference = p;
    preferenceChosen = true;
    saveSettings();
    sendChangeMessage();
}

void PluginCatalog::setDefaultPreferenceFor (juce::AudioProcessor::WrapperType w)
{
    if (preferenceChosen || ! hasAudioUnits) return;
    preference = w == juce::AudioProcessor::wrapperType_VST3 ? FormatPreference::vst3 : FormatPreference::audioUnit;
}

void PluginCatalog::loadSettings()
{
    auto xml = juce::XmlDocument::parse (settingsFile());
    if (xml == nullptr) return;
    if (hasAudioUnits && xml->hasAttribute ("formatPreference"))
    {
        preference = (FormatPreference) juce::jlimit (0, 2, xml->getIntAttribute ("formatPreference"));
        preferenceChosen = true;
    }
    if (auto* r = xml->getChildByName ("RECENT"))
        for (auto* e : r->getChildIterator())
            recent.add (e->getStringAttribute ("id"));
}

void PluginCatalog::saveSettings() const
{
    juce::XmlElement xml ("STSPLIT_SETTINGS");
    if (preferenceChosen) xml.setAttribute ("formatPreference", (int) preference);
    auto* r = xml.createNewChildElement ("RECENT");
    for (auto& id : recent)
        r->createNewChildElement ("PLUGIN")->setAttribute ("id", id);
    xml.writeTo (settingsFile());
}

} // namespace stsplit
