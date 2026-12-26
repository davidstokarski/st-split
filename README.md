# ST Split

Split a track at any frequency and run **your own plug-ins** on each side: a compressor on everything below
400 Hz, a distortion on everything above it, any Audio Unit or VST3 you own. Up to five splits, six bands. VST3 and AU for macOS
(Apple Silicon + Intel), VST3 for Windows and Linux. Built on [st-shell](https://github.com/davidstokarski/st-shell).

![ST Split](docs/screenshot.png)

## Download

**[⬇ Download ST Split for macOS (VST3 + AU)](https://github.com/davidstokarski/st-split/releases/latest/download/ST-Split-macOS.zip)**
· **[⬇ Download ST Split for Windows (VST3)](https://github.com/davidstokarski/st-split/releases/latest/download/ST-Split-Windows.zip)**
· **[⬇ Download ST Split for Linux (VST3)](https://github.com/davidstokarski/st-split/releases/latest/download/ST-Split-Linux.tar.gz)**
— or pick a version on the [Releases page](https://github.com/davidstokarski/st-split/releases).

On macOS:

1. Copy `ST Split.vst3` to `~/Library/Audio/Plug-Ins/VST3/` and `ST Split.component` to `~/Library/Audio/Plug-Ins/Components/`.
   The same folders in `/Library`, for every user of the Mac, work too.
2. The builds are ad-hoc signed (not notarised). If macOS blocks them, run once:
   ```bash
   sudo find /Library/Audio/Plug-Ins ~/Library/Audio/Plug-Ins -name "ST Split.*" -exec xattr -dr com.apple.quarantine {} +
   ```
   It asks for your Mac password, which stays invisible while you type.
3. Restart your DAW.

On Windows (64-bit, VST3), extract the zip and run `Install.cmd`, or copy the whole folder `ST Split.vst3` to
`C:\Program Files\Common Files\VST3\`. (There is a file with the same name inside it: with that file alone ST Split loads but
can't list your plug-ins, "VST3 scanning unavailable".) The builds aren't code-signed yet: if Windows warns you, choose More info, then Run anyway.

On Linux (64-bit Intel / AMD, VST3; Ubuntu 22.04, Debian 12, Fedora 36 or newer), extract the archive and run `./install.sh`,
or copy `ST Split.vst3` to `~/.vst3/`.

## Features

- Phase-coherent Linkwitz–Riley split (12 / 24 / 48 dB/oct): with nothing loaded the bands sum back to the input
  (flat magnitude). Drag a split on the display, wheel to nudge, double-click to type, Cmd-click to reset.
- **Up to 6 bands**: "+ Split" above a band adds a split where you click. The part below it keeps the band's plug-ins, the part
  above starts with none and the same settings. "Remove split" is in the menu of the split's slope; if both of its bands have
  plug-ins you choose whose stay. Both are one undo step.
- Up to 8 plug-ins per band, in series. **Add** from the "Add plug-in" row of either band's rack, by double-clicking a band on the
  display, or from the band's right-click menu. **Click** a plug-in to open its window, **drag** to reorder or to
  move it to another band (it keeps running), power icon to bypass, right-click to replace / move / remove.
- **Latency compensated**: the bands' chain latencies are lined up with each other, so plug-ins with lookahead
  or linear phase don't smear the crossover, and the total is reported to the host. Band and global Mix are
  latency-aligned too (parallel processing without combing).
- **See what your plug-ins do**: the "Changes" analyser shows the sound going in, in colour what the plug-ins added and as a
  dotted outline what they took away. Every plug-in has a small level meter. Post, Pre + Post and Off are in the footer.
- Per band: Level (also the pill handle on the display), Mix, Solo, Mute, Bypass.
- Everything is part of the state: sessions, presets and A/B hold the whole chain with each plug-in's settings,
  and adding / moving / removing / bypassing plug-ins is undoable.
- A plug-in that isn't installed on this machine stays in its slot (marked "Not installed") with its settings
  kept, so the session reopens correctly where it is installed.
- Plug-in list: Audio Units are read from the system registry (instant, nothing is loaded); VST3s are scanned in
  the background, incrementally, each one in a separate helper process (`ST Split Scanner`, inside the plug-in
  bundle): a plug-in that crashes or hangs while being listed is skipped and never affects your DAW. If the helper is missing
  or something such as antivirus software keeps it from running, the empty list says so and what to do. Format preference
  (AU / VST3 / both) and Rescan are in the gear menu. Cache: `~/Library/Application Support/Stokarski Studios/ST Split/`.

## Build

Expects `../st-shell` next to this repo (otherwise fetched from GitHub) and JUCE 9.0.5 in `../.st-deps/JUCE-9.0.5`
(otherwise fetched). Command Line Tools are enough.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Builds are copied to `~/Library/Audio/Plug-Ins/{VST3,Components}`. Validate the AU with `auval -v aufx Stsp StAu`.

Tests and UI snapshots:

```bash
cmake -S . -B build -DSTSPLIT_BUILD_TESTS=ON && cmake --build build
./build/tests/StSplitPluginTests_artefacts/Release/StSplitPluginTests                     # engine, hosting, state, stress
./build/tests/StSplitPluginTests_artefacts/Release/StSplitPluginTests --snapshot /tmp/snaps  # PNG renders of the UI
```

The tests host Apple's built-in Audio Units (always installed) and, when present, the ST Sat VST3.

Release (universal build → zip with the .vst3 and .component): `scripts/release.sh` (see st-shell `docs/RELEASING.md`).

## Contributing

See the shared [contributor notes](https://github.com/davidstokarski/st-shell/blob/main/CONTRIBUTING.md) in ST Shell. All PRs to `main` need approval from @davidstokarski.

## License

Copyright © 2026 David Stokarski. ST Split is free software under the
[GNU Affero General Public License, version 3](LICENSE) (`AGPL-3.0-only`), and so is every version published before the
license was added. Use it, change it and share it: whoever gets a copy from you, changed or not, gets the same
license and the source code. There is no warranty.

The license does not cover the names "ST Split" and "Stokarski Studios" or the ST logo (its section 7e). Pass on unchanged
copies under them, but give a changed version a name and a logo of its own.

Built on [ST Shell](https://github.com/davidstokarski/st-shell) and [JUCE](https://juce.com) (both AGPL-3.0). All licenses of
parts by others:
[THIRD-PARTY-LICENSES.txt](https://github.com/davidstokarski/st-shell/blob/main/resources/licenses/THIRD-PARTY-LICENSES.txt).
