# Current Handoff

Where this fork (`auditive-tokyo/camelcrusher-rebuilt`) stands now. How to build, test and release: `CLAUDE.md`. Compatibility facts and earlier packaging lessons: `docs/LEARNINGS.md`. The 0.7.x work log of the upstream project is in the git history.

## Status
- Latest release: v0.8.6 on GitHub Releases. One unsigned, not notarized installer (`.pkg`) with AU, VST2 and VST3, built by CI from the `release` branch.
- Formats: AU (an AUv3 UI extension inside `/Applications/CamelCrusher Host.app`), VST3, and a VST2 with the legacy identity (`CaCr`, 17 parameters, 20 programs, chunk state) so old Live sets reopen with their settings.
- Built for macOS 11.0 and later on Apple Silicon (`CAMELCRUSHER_MACOS_MIN_VERSION` sets the deployment target; `tools/validate_macos_package.sh` stops a release built for anything else). Up to 0.8.2 the target was not set, so CI built for macOS 26 only and the AU did not register on older systems. Checked on macOS 15; older versions are untested.
- Code: the shared core is `src/core` and `include/camelcrusher_recalled`; the format wrappers are `src/modern_au`, `src/modern_vst3` and `src/compat_vst2`; the macOS editor shared by AU and VST3 is `src/shared_ui` (VST2 has its own, `src/compat_vst2/CamelCrusherVst2Editor.mm`).
- Uninstaller: `packaging/macos/uninstall.command.in`, filled in by CMake so that it runs on its own; `uninstaller_unit` runs it on a disposable file system, and the release script runs the same test on the real payloads. Up to 0.8.2 it removed nothing; the one from 0.8.3 leaves the VST3 (its `Info.plist` has no identifier, so it is now recognised by class ID) and links in a root-owned `~/Library/Audio/Plug-Ins/VST2`.
- AU host app: the installer opens it once so that macOS registers the AU. It has no window and no Dock icon, and quits by itself once the AU is registered (after 30 s at the latest). Up to 0.8.4 it kept running until logout, so the installer and the uninstaller both stop a running copy.

## DSP From Static Analysis
- `ModernProcessor` follows the original plug-in's signal path as recovered by static analysis of the original VST2 binary (the original was read, never run). Only the algorithms were re-implemented; no original code or decompiler output is in this repo.
- Order per 64-frame slice: Mech -> filter -> Tube -> compressor -> dry/wet mix and volume -> hard clip at +-0.9999.
- Mech: gain `1 + 10m`, linear to 0.75, then a flat line that maps +-1 to +-1. Tube: gain `1 + 4t`, linear to 0.6, then a parabolic knee that maps +-1 to +-1 and folds back above it. Each runs only when Distortion is on and its amount is above zero.
- Filter: cookbook 2-pole low-pass, `Q = 1 + 6 * res`, cutoff `80 + 15920 * (-0.25 * log10(1 - knob))` Hz (80 Hz .. 16 kHz), cutoff glided in 16-frame steps, resonance applied at once, followed by a safety limiter (7.5 ms rise / 50 ms fall envelope, gain recovers over 7.5 s) that only acts above 1.0.
- Volume gain is `knob^2.737` (unity only at 1.0); mix and volume glide linearly across a slice. The previous output limiter and post-distortion tone filter were removed; they are not in the original.
- Compressor: input gain `1 / (1 - amount)` (amount is `0.99 * knob`, so up to 100x; up to 0.8.5 the knob was only capped at 0.99, which made quiet sounds too loud at high settings; it follows the previous slice's amount) into a stereo-linked parabolic limiter with a 0.31 knee that maps full scale to 1.0. The gain only goes down, at once, and climbs back to 1 over 0.25 ms. Without Phat the detector uses a 30 ms rise / 80 ms fall envelope; Phat skips the envelope, so the compressor reacts to every frame like a soft clipper. Levels far above full scale fold back to a negative gain, as in the original.
- Master On off is a full bypass in the original as well: the processor is not called and the input is passed through.
- Parameter smoothing as in the original's parameter objects: Cutoff, Res, Amount, Mix and Volume move to a new value in a straight line over 10 ms (`CrusherParameterRamp`; 441 frames at 44.1 kHz). The ramp advances by each 64-frame slice and the slice uses the value at its end; it only advances while its section is on (Mix and Volume: while Master is on), so a knob turned while its section is off finishes its ramp once the section is back on. The knobs start without a ramp after a reset. Mech and Tube are not smoothed: the original also advances their ramps by the whole host buffer before processing it, so with usual buffer sizes they change at once. The section switches change at once too (the original ramps them as well and switches at 0.5, a few ms later). Routing tests use Volume 1.0 for unity gain.

## Randomize
- Randomize does what the original's does, in all three formats (`modernRandomizeEdits` in `ModernPluginModel`): only the sections that are on get new settings. Distortion on: Mech and Tube from a zero-mean normal (deviation 0.6 and 1) clipped to 0..1, so each is 0 half the time. Filter on: Cutoff and Res uniform. Compressor on: Amount uniform, Phat on half the time. The switches, Master On, Mix and Volume are left alone (before, Randomize drew every parameter, and could turn Master off or the volume down).

## Factory Presets
- The built-in bank (`src/core/DefaultLegacyFactoryBank.cpp`) is byte for byte the original factory bank (`CamelCrusherPresetsA.fxb` from the original installer). Upstream had taken it from a saved Live set, where two presets had been edited: American Crunch had Mix 0 (so it played the dry signal only) and British Clean Mix 0.615. 0.8.2 restores Mix 1.0 for both, as in the original; `modern_runtime_smoke` checks the Mix of every preset.
- Preset menu: AU and VST3 list `Current State` (no preset selected, sound unchanged) and the 20 presets. VST2 lists only the 20 programs, as the original does: a host always has one of them selected and edits are stored in it, and old sets depend on that. `NSPopUpButton addItemWithTitle:` drops an existing item with the same title, so the menus are filled with `addProgramItem`; before 0.8.4 this hid the first preset in the AU.

## Open Items
- No A/B against the original: there is no Intel Mac here to run it. Parity rests on reading the binary and on listening.
- Old-set recall is verified on one instance of one Live set (Catalyst). More fixtures from other sets would raise confidence.
- Installer receipts still list AppleDouble-style `._*` entries (see `docs/LEARNINGS.md`).
- The VST3 bundle's `Info.plist` has empty version strings (`CFBundleShortVersionString`, `CFBundleVersion`).
- Quality Check and Release need GitHub's macOS arm64 runners. When none is free, the job is cancelled after 15 minutes in the queue; `retry-when-no-runner.yml` then reruns it until it gets one.
