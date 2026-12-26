# ST Split — guide for agents

ST Split splits the input at one to five frequencies and hosts the user's own AU / VST3 plug-ins on each band. It is built on
the shared module in `../st-shell` (https://github.com/davidstokarski/st-shell). Before changing anything, read the
shell docs:

- `../st-shell/CLAUDE.md` — non-negotiables (design, real-time safety, native menus, verification)
- `../st-shell/docs/DESIGN.md`, `../st-shell/docs/ARCHITECTURE.md`, `../st-shell/docs/EXAMPLES.md`
- `../st-sat` is the reference plugin for display / panel / footer patterns.

Plugin-specific notes:

- Parameters: `Source/Params.*` (IDs are permanent — never rename them). `num_bands` (2 to `kMaxBands` = 6, not automatable) says how
  many are in use; IDs follow ST Sat (`xover_<n>`, `b<n>_<suffix>`). `kMaxSlots` = plug-ins per band. The parameters of the first
  release have version hint 1 and stay first, in their order; everything after them has hint 2 or higher, or Logic's automation
  moves. Band parameters are named after the band's place ("Mid Level"), so their names change with the count.
- Splits: `StSplitProcessor::addSplit` / `removeSplit`, one undo step each. Adding divides a band: the part below keeps index,
  plug-ins and settings, the new one above gets a copy of the settings and no plug-ins. Bands above move by one index, and so
  does what a host's automation lane controls. Read frequencies with `getCrossover` (in order, `getCrossoverRange` apart), never
  the raw parameters. Loop over `getNumBands()`; only storage is sized `kMaxBands`.
- DSP: `Source/dsp/Engine.*` — input gain → `st::dsp::Crossover` → per band: chain (`BandProcessor`), dry delayed by
  the chain latency, mix / level / mute-solo → per-band alignment delay to the slowest chain → sum → output gain.
  Offline-testable; tests use a fake `BandProcessor`. `process (..., tapChains)` also fills two mono taps, the summed bands
  before and after their chains, aligned: `StSplitProcessor::chainInAnalyzer` / `chainOutAnalyzer` (off until the "Changes"
  analyser switches them on; see the header for what is in them). Slot meters: `ChainHost::readSlotPeak`.
  Another number of bands fades out (5 ms), switches the crossover and fades in; delay lines of a band that comes back are
  silenced by age (`silenceStale`).
- Hosting: `Source/host/ChainHost.*`. The chain lives in `apvts.state` (`CHAINS/BAND/SLOT` + `PLUGIN` description +
  base64 `state`); every edit is an undoable tree change and `reconcile()` turns the tree into live instances
  (kept by slot uid); bands not in use keep their tree but aren't loaded. While bands move (`insertBand`, `removeBand`, undo of
  either) `bandsMoving` makes the audio thread keep its previous settings until the moved chains are published
  (`AudioScope::canTakeSettings`), so parameters and chains switch in the same block. Audio thread:
  `ChainHost::AudioScope` try-locks the published snapshot for one block; edits swap the snapshot under that lock and destroy removed instances only afterwards. Never call into a hosted
  instance from the audio thread outside `AudioScope`, and never block the audio thread on the lock.
  Two more rules, both from crashes: (1) never read `apvts.state` in `ChainHost`; a host may restore a session on its own thread, where
  JUCE exchanges that member. Work on `getChainsTree()` (a second handle, exchanged under a lock in `takeState`, which also completes
  older sessions first). While `fullReloadPending` is set the tree is ahead of the plug-ins, so their settings must not be written into
  it. They are written through `ProcessorBase::changeQuietly`: that is no edit, and the host must not ask to save for it. Only what
  the user has changed inside a plug-in is written openly (`Slot::edited`, `flushEdits`), once it has come to rest, and the shell tells
  the host. An edit is a parameter that changes within the plug-in's own gesture, or anything it reports while the user clicks or types
  in its window (`PluginWindow::isUserAtWork`, macOS only); never call one what a plug-in reports by itself (`testHostedEdits` in `--taps`).
  (2) Never destroy a hosted instance yourself: hand it to `closePlugin` (`Source/host/PluginCloser.*`). macOS can still have a call
  to an Audio Unit's listener queued on the main run loop and throws if it is gone, so AUs are destroyed a few rounds of the loop later.
- Plug-in list: `Source/host/PluginCatalog.*` (process-wide `SharedResourcePointer`): AUs from the component
  registry (`AudioUnitList.cpp`, no instantiation); VST3s are opened only by the `ST Split Scanner` helper
  (`scanner/Main.cpp`, embedded in each bundle's `Contents/Helpers` by CMake before JUCE re-signs and installs),
  one process per bundle, so a plug-in that crashes while being listed can't take the DAW down. Never add an
  in-process fallback: that crashed Logic (a VST3 crashed in its initialisers on our scan thread). ST Split never
  lists itself. `getScannerState()` says why it can't scan (on Windows people copy only the file inside the bundle, or
  antivirus software removes or blocks the helper); the empty browser shows what to do (`noteForEmptyList`). Every scan starts
  the helper without work first (exit code 1): a bundle nobody could look into must never be marked as broken.
- Look: the family's silk style (`Theme::Style::silk`, same neutral graphite as ST Sat / ST EQ, white logo, no tinted
  backdrop). Low is warm white, High purple, the bands between them in between (`getBandColour`), and every control of a band
  uses that band's colour. Red is only for plug-ins that aren't installed. Tokens in `Source/ui/Style.cpp::applyTheme`; `GlassPane` (`Source/ui/Glass.*`) is
  the one place that decides how glass looks (st::FrostPane over the display's scene): racks, band panel and browser.
- UX: everything is edited on the display. Band header with S / M for the selected or hovered band (hold = momentary,
  Cmd-click = exclusive); a frequency pill per split (drag, double-click types, Cmd-click resets) with its slope tab (menu: slopes, Remove split); "+ Split"
  above the selected or hovered band (the strip between header and rack, follows the pointer, click adds); one
  level line with a pill per band (vertical = level, sideways = move its splits, double-click types, Cmd-click resets); one
  band panel that glides under the selected band. A band's plug-ins are the rows of one glass rack in its column (click
  opens, Option-click bypasses, Cmd-click removes, drag reorders or moves to another band). "Add plug-in" is always the
  last row in **every** rack until a band is full, and opens the browser for its own band whichever band is selected
  (`tests/UiTests.cpp`). Pills, racks and level handles of narrow bands are spread so they never overlap
  (`SplitDisplay::updatePlaces`): take positions from there, not from the frequencies.
- Analyser modes (`uiState "analyzer"`, the numbers are stored in sessions): 0 Off, 1 Post, 2 Pre + Post, 3 Changes. New
  instances start with Changes (set in the processor's constructor); a session without a stored mode shows Post, as the
  released versions did. Changes compares what goes into the plug-ins with what comes out (`ChangesAnalyzer`, the same span
  of samples from both taps): grey body = input, solid in the band's colour = added, dotted = taken away.
- UI: `Source/ui/SplitDisplay.*` (display + gestures), `Source/ui/SpectrumRaster.*` (the analyser picture, written pixel by
  pixel; `ColumnStroke.h` draws curves the same way: stroking wide paths was the most expensive part of a frame. It only
  writes what changes and has to look like `tests/PlainRaster.h`, which works out every pixel),
  `Source/ui/InsertStack.*` (the racks, drag & drop, meters), `Source/ui/BandPanel.*` (gliding band panel) with
  `Source/ui/BandKnob.*` (Mix with a value arc, Level as a tick dial with 0 dB straight up), `Source/ui/PluginWindow.*`
  (hosted editors; the editor closes them on `slotRemoved` before instances die), `Source/ui/PluginBrowser.*` (searchable
  plug-in browser for Add / Replace; `buildRows` is the tested search), `Source/ui/Footer.*`, `Source/PluginEditor.*` (places
  the racks over their columns and glides the panel every frame).
- While music plays only the analyser may be drawn anew. What stands still is kept as pictures: the display's front
  (`SplitDisplay::repaintAll` renews it: call that, not `repaint`, when anything but the levels changes), the rows of the racks,
  the browser's sheet (`WindowPicture`), what lies behind the glass (`GlassPicture`). `--display` compares them with new ones;
  `--load` measures (options: `st_load.h` in the shell).
- Verify: `StSplitPluginTests` (engine null tests, Apple AU + ST Sat VST3 hosting, undo, state, A/B, block sizes,
  Add plug-in in every band, several splits: `--splits`, the display's pictures: `--display`),
  `StSplitPluginTests --snapshot <dir>` (look at the PNGs), `auval -v aufx Stsp StAu`.
  Broken installations, a blocked scanner, closing the DAW during a scan: `--scan` (only touches a temporary folder; on Windows it
  also scans with the built bundle in a host, with a real click).
  Old sessions: `--state-compat` (states, presets and audio of the released binaries, `tests/fixtures/README.md`; part of
  the normal run). Analyser taps and slot meters: `--taps`.
  After touching `Source/host`: `--splits` in a build with `-fsanitize=thread` (it restores sessions on another thread and closes
  plug-ins whose parameters are moving) must report nothing.
  Website videos: `StSplitPluginTests --video <dir> [scene ...]` (`tests/VideoRender.cpp`, on the shell's
  `st_shell/testing/st_video.h`; hosts Apple's AUs): scenes distort-highs, delay-top.
- Anything reusable belongs in st-shell, not here.
