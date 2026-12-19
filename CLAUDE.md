# ST Split — guide for agents

ST Split splits the input at a frequency and hosts the user's own AU / VST3 plug-ins on each band. It is built on
the shared module in `../st-shell` (https://github.com/davidstokarski/st-shell). Before changing anything, read the
shell docs:

- `../st-shell/CLAUDE.md` — non-negotiables (design, real-time safety, native menus, verification)
- `../st-shell/docs/DESIGN.md`, `../st-shell/docs/ARCHITECTURE.md`, `../st-shell/docs/EXAMPLES.md`
- `../st-sat` is the reference plugin for display / panel / footer patterns.

Plugin-specific notes:

- Parameters: `Source/Params.*` (IDs are permanent — never rename them). `kMaxBands` = 2 today; IDs follow ST Sat
  (`xover_<n>`, `b<n>_<suffix>`) so more split points can be added without renaming. `kMaxSlots` = plug-ins per band.
- DSP: `Source/dsp/Engine.*` — input gain → `st::dsp::Crossover` → per band: chain (`BandProcessor`), dry delayed by
  the chain latency, mix / level / mute-solo → per-band alignment delay to the slowest chain → sum → output gain.
  Offline-testable; tests use a fake `BandProcessor`. `process (..., tapChains)` also fills two mono taps, the summed bands
  before and after their chains, aligned: `StSplitProcessor::chainInAnalyzer` / `chainOutAnalyzer` (off until the "Changes"
  analyser switches them on; see the header for what is in them). Slot meters: `ChainHost::readSlotPeak`.
- Hosting: `Source/host/ChainHost.*`. The chain lives in `apvts.state` (`CHAINS/BAND/SLOT` + `PLUGIN` description +
  base64 `state`); every edit is an undoable tree change and `reconcile()` turns the tree into live instances
  (kept by slot uid). Audio thread: `ChainHost::AudioScope` try-locks the published snapshot for one block; edits
  swap the snapshot under that lock and destroy removed instances only afterwards. Never call into a hosted
  instance from the audio thread outside `AudioScope`, and never block the audio thread on the lock.
- Plug-in list: `Source/host/PluginCatalog.*` (process-wide `SharedResourcePointer`): AUs from the component
  registry (`AudioUnitList.cpp`, no instantiation); VST3s are opened only by the `ST Split Scanner` helper
  (`scanner/Main.cpp`, embedded in each bundle's `Contents/Helpers` by CMake before JUCE re-signs and installs),
  one process per bundle, so a plug-in that crashes while being listed can't take the DAW down. Never add an
  in-process fallback: that crashed Logic (a VST3 crashed in its initialisers on our scan thread). ST Split never
  lists itself.
- Look: the family's silk style (`Theme::Style::silk`, same neutral graphite as ST Sat / ST EQ, white logo, no tinted
  backdrop). Low is warm white, High purple (`getBandColour`), and every control of a band uses that band's colour. Red is
  only for plug-ins that aren't installed. Tokens in `Source/ui/Style.cpp::applyTheme`; `GlassPane` (`Source/ui/Glass.*`) is
  the one place that decides how glass looks (st::FrostPane over the display's scene): racks, band panel and browser.
- UX: everything is edited on the display. Band header with S / M for the selected or hovered band (hold = momentary,
  Cmd-click = exclusive); the split's frequency pill (drag, double-click types, Cmd-click resets) with its slope tab; one
  level line with a pill per band (vertical = level, sideways = move the split, double-click types, Cmd-click resets); one
  band panel that glides under the selected band. A band's plug-ins are the rows of one glass rack in its column (click
  opens, Option-click bypasses, Cmd-click removes, drag reorders or moves to the other band). "Add plug-in" is always the
  last row in **both** racks until a band is full, and opens the browser for its own band whichever band is selected
  (`tests/UiTests.cpp`).
- Analyser modes (`uiState "analyzer"`, the numbers are stored in sessions): 0 Off, 1 Post, 2 Pre + Post, 3 Changes. New
  instances start with Changes (set in the processor's constructor); a session without a stored mode shows Post, as the
  released versions did. Changes compares what goes into the plug-ins with what comes out (`ChangesAnalyzer`, the same span
  of samples from both taps): grey body = input, solid in the band's colour = added, dotted = taken away.
- UI: `Source/ui/SplitDisplay.*` (display + gestures), `Source/ui/SpectrumRaster.*` (the analyser picture, written pixel by
  pixel; `ColumnStroke.h` draws curves the same way: stroking wide paths was the most expensive part of a frame),
  `Source/ui/InsertStack.*` (the racks, drag & drop, meters), `Source/ui/BandPanel.*` (gliding band panel) with
  `Source/ui/BandKnob.*` (Mix with a value arc, Level as a tick dial with 0 dB straight up), `Source/ui/PluginWindow.*`
  (hosted editors; the editor closes them on `slotRemoved` before instances die), `Source/ui/PluginBrowser.*` (searchable
  plug-in browser for Add / Replace; `buildRows` is the tested search), `Source/ui/Footer.*`, `Source/PluginEditor.*` (places
  the racks over their columns and glides the panel every frame).
- Verify: `StSplitPluginTests` (engine null tests, Apple AU + ST Sat VST3 hosting, undo, state, A/B, block sizes,
  Add plug-in in both bands),
  `StSplitPluginTests --snapshot <dir>` (look at the PNGs), `auval -v aufx Stsp StAu`.
  Old sessions: `--state-compat` (states, presets and audio of the released binaries, `tests/fixtures/README.md`; part of
  the normal run). Analyser taps and slot meters: `--taps`.
  Website videos: `StSplitPluginTests --video <dir> [scene ...]` (`tests/VideoRender.cpp`, on the shell's
  `st_shell/testing/st_video.h`; hosts Apple's AUs): scenes distort-highs, delay-top.
- Anything reusable belongs in st-shell, not here.
