# State fixtures

Saved by the **released** ST Split binaries (`dist/ST Split 0.1.0`, `0.1.1`), hosted as VST3 and AU. Never regenerate them
with new code: they stand for the sessions people already have. `StateCompat.cpp` loads them (`StSplitPluginTests --state-compat`,
also part of the normal run).

| File | What |
|---|---|
| `<version>-<state>.vst3.gz` | the component chunk a VST3 host stores |
| `<version>-<state>.au.gz` | the `jucePluginState` data of the AU's ClassInfo |
| `<version>-user.stpreset.gz` | a user preset with chains, saved with the header's Save button |
| `released-params.csv` | every parameter: host ID, param ID, name, default, steps, text, choices, and its value after the old plug-in loaded each state |
| `released-hosted.csv` | the parameters of every hosted Audio Unit in the `chains*` states, read from what the old plug-in saved for them |
| `released-host.csv` | latency per state, the AU's parameter list |
| `released-<state>.f32.gz` | blocks 92..95 of 96 x 512 samples of noise at 48 kHz through that state, left then right |

The states, tables and audio of 0.1.0 and 0.1.1 are the same but for the version number in the states.

States: `default`; `dense` (every parameter away from its default); `dense_audible` (the same idea, with a sound worth comparing);
`chains` (both bands with plug-ins, one bypassed, two that are not installed, partial mixes); `chains_full` (eight in one band, none in
the other, 48 dB/oct); `chains_latency` (bands with different latencies); `chains_bypass` (one band bypassed, the other muted);
`analyzer0..2` (`chains` after the editor was open, with the analyser Off / Post / Pre + Post); `preset_a` / `preset_b` (factory preset,
A / B); `preset_saved` (after saving the user preset); `sweep000..100` (every parameter at that percentage of its range).

The hosted plug-ins are Apple's own Audio Units (component version 1.6.0), so on other systems than macOS the chains load as "not
supported": the test then checks that their slots and settings are kept. A Mac with other versions of them skips the comparison of
sound, latency and saved bytes of the hosted plug-ins.

The fixtures are public. They must not hold user names, folders or plug-ins from anybody's computer: the test looks for that.

For a new release: build `capture/`, run it on the released binaries (from `dist/`, nothing gets installed), add the new `<version>-*`
files. If the tables changed (parameters added at the end), keep the old ones as they are: they list what older sessions rely on.

```bash
cmake -S tests/fixtures/capture -B <build> -G Ninja -DCMAKE_BUILD_TYPE=Release -DJUCE_DIR=<JUCE> && cmake --build <build>
CFFIXED_USER_HOME=<empty folder> <build>/capture_artefacts/Release/capture "dist/ST Split <v>/ST Split.vst3" "dist/ST Split <v>/ST Split.component" <v> <out>
```
