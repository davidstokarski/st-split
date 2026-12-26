// The VST3 scan when ST Split isn't installed the way it should be, or something gets in the scanner's way. Everything
// happens in a temporary folder: neither the user's plug-in folders nor their list of plug-ins are touched.
#include "PluginProcessor.h"
#include "ui/PluginBrowser.h"
#include <st_shell/testing/st_test_app.h>

using namespace stsplit;
using State = PluginCatalog::ScannerState;

namespace
{
int failures = 0;
void check (bool ok, const juce::String& what)
{
    std::cout << (ok ? "  ok   " : "  FAIL ") << what << std::endl;
    if (! ok) ++failures;
}

#if JUCE_WINDOWS
const juce::String scannerName ("ST Split Scanner.exe"), binaryFolder ("x86_64-win");
#else
const juce::String scannerName ("ST Split Scanner"), binaryFolder ("x86_64-linux");
#endif

juce::File makeFile (const juce::File& f)
{
    f.create();
    return f;
}

/** A program that stands in for the helper: `body` runs when it gets work; without any it ends like the real one. */
juce::File makeHelper (const juce::File& folder, const juce::String& name, const juce::String& body, int exitCodeWithoutWork = 1)
{
   #if JUCE_WINDOWS
    const auto f = folder.getChildFile (name + ".cmd");
    f.replaceWithText ("@if \"%~1\"==\"\" exit " + juce::String (exitCodeWithoutWork) + "\r\n@" + body + "\r\n");
   #else
    const auto f = folder.getChildFile (name + ".sh");
    f.replaceWithText ("#!/bin/sh\n[ $# -eq 0 ] && exit " + juce::String (exitCodeWithoutWork) + "\n" + body + "\n", false, false, "\n");
   #endif
    f.setExecutePermission (true);
    return f;
}

bool waitUntil (const std::function<bool()>& done, double seconds)
{
    for (int i = 0; i < (int) (seconds * 50.0) && ! done(); ++i) st::pumpMessages (0.02);
    return done();
}

void testInstallations (const juce::File& temp)
{
    std::cout << "Finding the scanner\n";
    const auto installed = temp.getChildFile ("VST3");
    const juce::FileSearchPath folders (installed.getFullPathName());
    auto stateOf = [&] (const juce::File& binary) { return PluginCatalog::getScannerStateFor (binary, PluginCatalog::getScannerFor (binary, folders)); };

    // What Windows users do: the folder "ST Split.vst3" has a file of that name inside, and only that gets copied.
    const auto lone = makeFile (temp.getChildFile ("Lone/ST Split.vst3"));
    check (stateOf (lone) == State::binaryOnly, "only the file inside the bundle was copied: recognised");

    const auto contents = installed.getChildFile ("ST Split.vst3/Contents");
    const auto binary = makeFile (contents.getChildFile (binaryFolder).getChildFile ("ST Split.vst3"));
    check (stateOf (binary) == State::missing, "a bundle whose scanner was removed: recognised, and not mistaken for a lone file");

    const auto helper = makeFile (contents.getChildFile ("Helpers").getChildFile (scannerName));
    check (stateOf (binary) == State::ready && PluginCatalog::getScannerFor (binary) == helper, "a complete bundle finds its own scanner");
    check (stateOf (lone) == State::ready && PluginCatalog::getScannerFor (lone, folders) == helper,
           "a lone file next to a proper installation uses the scanner of that one");

    std::cout << "What the empty browser says\n";
    using Browser = PluginBrowser;
    juce::StringArray help;
    for (auto s : { State::binaryOnly, State::missing, State::blocked })
    {
        const auto n = Browser::noteForEmptyList (s, false, 0);
        if (n.title.isNotEmpty() && n.text.isNotEmpty()) help.addIfNotAlreadyThere (n.text);
        check (Browser::noteForEmptyList (s, false, 12).text.isEmpty(), "a search without a match isn't blamed on the installation");
    }
    check (help.size() == 3, "each reason has its own advice");
    check (Browser::noteForEmptyList (State::ready, true, 0).title != Browser::noteForEmptyList (State::ready, false, 0).title, "scanning and nothing found differ");
}

void testScans (const juce::File& temp)
{
    std::cout << "Scans that can't work\n";
    const auto bundles = temp.getChildFile ("Bundles");
    for (auto* name : { "One.vst3", "Two.vst3", "Three.vst3" }) bundles.getChildFile (name).createDirectory();
    PluginCatalog::setSearchPath (juce::FileSearchPath (bundles.getFullPathName()));

    int run = 0;
    auto scanWith = [&] (const juce::File& helper, auto&& then)
    {
        PluginCatalog::setDataDirectory (temp.getChildFile ("Data " + juce::String (++run)));
        PluginCatalog::setScannerExecutable (helper);
        PluginCatalog catalog;
        catalog.refresh();
        const bool ended = waitUntil ([&] { return ! catalog.isScanning(); }, 20.0);
        then (catalog, ended);
    };

    scanWith (temp.getChildFile ("nothing here"), [] (PluginCatalog& c, bool ended)
    {
        check (ended && c.getScannerState() == State::missing && c.getSkippedFiles().isEmpty(), "no scanner: no scan, and no plug-in is marked as broken");
    });

    // Starting the file fails (as it does for a program that Windows' rules block).
    const auto notAProgram = temp.getChildFile ("not-a-program.exe");
    notAProgram.replaceWithText ("This is not a program.");
    scanWith (notAProgram, [] (PluginCatalog& c, bool ended)
    {
        check (ended && c.getScannerState() == State::blocked, "a scanner that can't be started is reported");
        check (c.getSkippedFiles().isEmpty(), "... and no plug-in is marked as broken for it (" + juce::String (c.getSkippedFiles().size()) + ")");
    });

    // It starts, but is ended from outside or lacks something: any exit code but its own.
    scanWith (makeHelper (temp, "killed", "exit 5", 5), [&] (PluginCatalog& c, bool ended)
    {
        check (ended && c.getScannerState() == State::blocked && c.getSkippedFiles().isEmpty(), "a scanner that is stopped right away: the same");
        PluginCatalog::setScannerExecutable (makeHelper (temp, "allowed", "exit 2"));
        c.rescanAll();
        waitUntil ([&] { return ! c.isScanning(); }, 20.0);
        check (c.getScannerState() == State::ready && c.getSkippedFiles().size() == 3, "Rescan once it is allowed: every bundle gets looked at");
    });

    scanWith (makeHelper (temp, "crashes", "exit 77"), [] (PluginCatalog& c, bool ended)
    {
        check (ended && c.getScannerState() == State::ready && c.getSkippedFiles().size() == 3, "plug-ins that crash the scanner are still skipped");
    });

    // The DAW closes during a scan: the helper goes at once, and the bundle it was on is looked at next time.
    std::cout << "Closing the DAW during a scan\n";
   #if JUCE_WINDOWS
    // (endless, and without a program of its own: one would outlive cmd.exe and keep the test's log file open)
    const auto slow = makeHelper (temp, "slow", "for /l %%i in (0,0,1) do @rem");
   #else
    const auto slow = makeHelper (temp, "slow", "exec sleep 20");
   #endif
    PluginCatalog::setDataDirectory (temp.getChildFile ("Data slow"));
    PluginCatalog::setScannerExecutable (slow);
    {
        auto catalog = std::make_unique<PluginCatalog>();
        catalog->refresh();
        check (waitUntil ([&] { return catalog->getScanProgress().isNotEmpty(); }, 20.0), "scan started");
        st::pumpMessages (0.3);
        const auto before = juce::Time::getMillisecondCounter();
        catalog.reset();
        const auto ms = juce::Time::getMillisecondCounter() - before;
        check (ms < 2000, "the scan stops at once (" + juce::String (ms) + " ms)");
    }
    {
        PluginCatalog next;
        check (next.getSkippedFiles().isEmpty(), "no plug-in is marked as broken for it");
    }
    PluginCatalog::setDataDirectory ({});
}

#if JUCE_WINDOWS
/** The real thing: the built bundle, copied somewhere as an installation does it, loaded like a DAW does and opened. A
    click on "Add plug-in" opens the browser, which starts the scan of Windows' own VST3 folders: ST Split has to find
    itself, its scanner and the plug-in there without any help from a test. */
void testInstalledPlugin (const juce::File& temp, const juce::File& builtBinary, const juce::File& effect)
{
    std::cout << "The built plug-in in a host\n";
    const auto builtBundle = builtBinary.getParentDirectory().getParentDirectory().getParentDirectory();
    const auto bundle = temp.getChildFile ("Program Files/VST3").getChildFile (builtBundle.getFileName());
    const auto userFolder = juce::File::getSpecialLocation (juce::File::windowsLocalAppData).getChildFile ("Programs/Common/VST3");
    const auto installedEffect = userFolder.getChildFile ("ST Split scan test.vst3");
    const auto cache = PluginCatalog::getDataDirectory().getChildFile ("VST3 Plug-ins.xml");
    installedEffect.deleteRecursively();
    cache.deleteFile();
    check (builtBundle.copyDirectoryTo (bundle), "copied to " + bundle.getFullPathName());

    // (a bundle's binary has the bundle's name)
    const auto fixtureBinary = effect.getChildFile ("Contents/x86_64-win").getChildFile (effect.getFileName());
    const auto installedBinary = installedEffect.getChildFile ("Contents/x86_64-win").getChildFile (installedEffect.getFileName());
    installedBinary.getParentDirectory().createDirectory();
    check (fixtureBinary.copyFileTo (installedBinary), "an effect installed in " + userFolder.getFullPathName());

    juce::VST3PluginFormat format;
    juce::OwnedArray<juce::PluginDescription> found;
    format.findAllTypesForFile (found, bundle.getFullPathName());
    juce::String error;
    auto plugin = found.isEmpty() ? nullptr : format.createInstanceFromDescription (*found[0], 48000.0, 512, error);
    check (plugin != nullptr, "loads " + error);
    if (plugin != nullptr)
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
        juce::Component window;
        window.setOpaque (true);
        window.setBounds (40, 40, editor->getWidth(), editor->getHeight());
        window.addAndMakeVisible (*editor);
        window.addToDesktop (juce::ComponentPeer::windowHasTitleBar);
        window.setAlwaysOnTop (true);
        window.setVisible (true);
        window.toFront (true);
        st::pumpMessages (1.5);

        // "Add plug-in" in the rack of the lower of two bands
        RECT area {};
        GetClientRect ((HWND) window.getWindowHandle(), &area);
        POINT p { (LONG) (area.right * 0.217), (LONG) (area.bottom * 0.165) };
        ClientToScreen ((HWND) window.getWindowHandle(), &p);
        SetCursorPos (p.x, p.y);
        st::pumpMessages (0.3);
        mouse_event (MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
        st::pumpMessages (0.06);
        mouse_event (MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
        check (waitUntil ([&] { return cache.loadFileAsString().contains (installedEffect.getFileName()); }, 90.0),
               "the scan lists the installed effect");
        window.removeChildComponent (editor.get());
        editor.reset();
        plugin.reset();
        st::pumpMessages (0.2);
    }
    installedEffect.deleteRecursively();
}
#endif
} // namespace

int runScanTests (const juce::File& builtBinary, const juce::File& effect)
{
    failures = 0;
    const auto temp = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("st-split-scan-tests", {}, false);   // (no spaces: cmd.exe)
    testInstallations (temp);
    testScans (temp);
    PluginCatalog::setScannerExecutable ({});
    PluginCatalog::setSearchPath ({});
   #if JUCE_WINDOWS
    testInstalledPlugin (temp, builtBinary, effect);
   #else
    juce::ignoreUnused (builtBinary, effect);
   #endif
    temp.deleteRecursively();
    return failures;
}
