#pragma once
#include "../Params.h"

namespace stsplit
{

/** The user's effect plug-ins, shared by every ST Split instance in the process (juce::SharedResourcePointer).

    - Audio Units come straight from the system's component registry (no plug-in is loaded to list them), so the
      list is complete and instant.
    - VST3s are scanned on a background thread with JUCE's PluginDirectoryScanner (incremental: only new or changed
      bundles are looked at), but every bundle is opened by the "ST Split Scanner" helper in its own process
      (<plug-in bundle>/Contents/Helpers). A plug-in that crashes or hangs while being opened only takes the helper
      down and is skipped from then on; nothing unknown is ever loaded into the DAW just to list it. Without the
      helper there is no VST3 scan at all (never an in-process fallback): getScannerState() says why, the browser
      shows it. Results are cached in
      ~/Library/Application Support/Stokarski Studios/ST Split/ (Windows: %APPDATA%/Stokarski Studios/ST Split/,
      Linux: ~/.config/Stokarski Studios/ST Split/).
    - ST Split itself is never offered (no recursion).

    All public functions are message-thread only unless noted. Listen with ChangeListener for scan progress. */
class PluginCatalog : public juce::ChangeBroadcaster, private juce::Thread
{
public:
    PluginCatalog();
    ~PluginCatalog() override;

    enum class FormatPreference { audioUnit = 0, vst3 = 1, both = 2 };
   #if JUCE_MAC
    static constexpr bool hasAudioUnits = true;
   #else
    static constexpr bool hasAudioUnits = false;   // only VST3s: no format to prefer
   #endif

    juce::AudioPluginFormatManager& getFormatManager() noexcept { return formats; }

    /** Insertable effects, sorted by manufacturer then name. With audioUnit / vst3, a plug-in installed in both
        formats is listed once, in the preferred format. */
    std::vector<juce::PluginDescription> getEffects() const;

    /** Re-reads the Audio Unit registry and starts an incremental VST3 scan unless one is running. Cheap to call. */
    void refresh();
    /** Forgets cached VST3 results (and skipped bundles) and scans everything again. */
    void rescanAll();
    /** True until refresh() has been called once in this process (the list may be stale / incomplete). */
    bool needsInitialRefresh() const noexcept { return ! refreshedOnce; }

    bool isScanning() const noexcept { return isThreadRunning(); }

    /** Whether VST3s can be scanned, and if not, why (those already in the cache are still offered). */
    enum class ScannerState
    {
        ready,
        binaryOnly,   ///< only the .vst3 file from inside the bundle's folder was copied, so there is no helper (Windows)
        missing,      ///< the bundle is there, the helper in it is not (deleted by antivirus software, for example)
        blocked       ///< the helper is there, but something keeps it from running (known after a scan was tried)
    };
    ScannerState getScannerState() const;
    /** The same for an ST Split binary and the helper found for it, without `blocked`. */
    static ScannerState getScannerStateFor (const juce::File& binary, const juce::File& scanner);

    /** The helper that opens VST3 bundles out of process: next to the plug-in binary, or the override. */
    static juce::File getScannerExecutable();
    /** Where the helper is for an ST Split binary (the file inside the bundle, or the standalone program). If it isn't
        there, the helper of a complete ST Split in one of `installFolders` does: a lone copy of the binary somewhere
        else must not stop a proper installation from scanning. */
    static juce::File getScannerFor (const juce::File& binary, const juce::FileSearchPath& installFolders = {});
    /** For tests and tools whose executable isn't inside an ST Split bundle. */
    static void setScannerExecutable (const juce::File&);
    /** For tests: scan these folders instead of the system's VST3 folders. */
    static void setSearchPath (const juce::FileSearchPath&);
    /** For tests: keep the caches here instead of in the user's folder ({} = the user's). Set it before making a catalogue. */
    static void setDataDirectory (const juce::File&);
    /** The KnownPluginList scanner that opens VST3 bundles in the helper process (the catalogue installs one).
        `onNotOpened` gets the bundles the helper never judged: it couldn't start, or the scan was cancelled. */
    static std::unique_ptr<juce::KnownPluginList::CustomScanner> makeOutOfProcessScanner (std::function<void (const juce::String&)> onNotOpened = {});
    /** Seconds a bundle may take to open before the helper is killed and the bundle skipped. */
    static constexpr int scanTimeoutSeconds = 30;
    /** Name of the bundle being scanned (any thread). */
    juce::String getScanProgress() const;
    /** Bundles skipped because they crashed or failed while scanning. */
    juce::StringArray getSkippedFiles() const;

    void noteUsed (const juce::PluginDescription&);
    std::vector<juce::PluginDescription> getRecent() const;

    FormatPreference getPreference() const noexcept { return preference; }
    void setPreference (FormatPreference);
    /** Picks the default preference for a host: AU in AU hosts, VST3 in VST3 hosts (until the user chooses). */
    void setDefaultPreferenceFor (juce::AudioProcessor::WrapperType);

    /** True for ST Split itself (in any format). */
    static bool isSelf (const juce::PluginDescription&);
    /** "AU" / "VST3". */
    static juce::String shortFormatName (const juce::PluginDescription&);

    static juce::File getDataDirectory();

private:
    juce::AudioPluginFormatManager formats;
    std::vector<juce::PluginDescription> audioUnits;
    juce::KnownPluginList vst3List;
    juce::StringArray recent;   // identifier strings, most recent first
    FormatPreference preference = hasAudioUnits ? FormatPreference::audioUnit : FormatPreference::vst3;
    bool preferenceChosen = false, refreshedOnce = false;

    std::atomic<bool> scannerBlocked { false };
    juce::StringArray notOpened;   // scan thread only: bundles of this scan that nobody looked into

    mutable juce::CriticalSection progressLock;
    juce::String progress;

    void run() override;
    void loadSettings();
    void saveSettings() const;
    juce::File vst3CacheFile() const    { return getDataDirectory().getChildFile ("VST3 Plug-ins.xml"); }
    juce::File deadMansPedalFile() const { return getDataDirectory().getChildFile ("VST3 Scan Pending.txt"); }
    juce::File settingsFile() const     { return getDataDirectory().getChildFile ("Settings.xml"); }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginCatalog)
};

/** Lists installed Audio Unit effects (aufx / aumf) from the component registry without instantiating them.
    Descriptions match the ones JUCE's AudioUnitPluginFormat produces (same identifier and unique ID). */
std::vector<juce::PluginDescription> listAudioUnitEffects();

} // namespace stsplit
