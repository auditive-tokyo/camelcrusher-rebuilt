# CamelCrusher Rebuilt

![CamelCrusher UI preview](docs/assets/camelcrusher-ui-preview.png)

`CamelCrusher Rebuilt` is a native Apple Silicon remake of CamelCrusher for modern macOS.

It is built around a simple goal: old sessions should open again. If you have older projects that used CamelCrusher, `CamelCrusher Rebuilt` is meant to let those sessions reopen on Apple Silicon Macs while also giving modern Mac users a native way to keep using the plug-in without depending on the original abandoned setup.

It currently targets:

- `AU`
- `VST2`
- `VST3`

The current host-facing plug-in name is still `CamelCrusher`.

## Download

This is a fork of [lostlessvisuals/camelcrusher-rebuilt](https://github.com/lostlessvisuals/camelcrusher-rebuilt). From 0.8.0 the distortion, filter, compressor, Phat and mix stages were rebuilt from static analysis of the original plug-in.

Download the latest macOS installer from [GitHub Releases](https://github.com/auditive-tokyo/camelcrusher-rebuilt/releases/latest). The installer is not signed or notarized; the release page explains how to open it.

> **Unofficial.** This project is not affiliated with or endorsed by Apple Inc. or Camel Audio. It is provided as is, without warranty. Use it at your own risk.

The upstream 0.7.x installers are still in [`downloads/`](downloads/) ([0.7.4 release notes](docs/RELEASE_0.7.4.md)).

## Why

CamelCrusher was a staple plug-in for a lot of Mac users, but on modern macOS, and especially on Apple Silicon, the original workflow became increasingly fragile or unavailable. `CamelCrusher Rebuilt` exists to bring that workflow back in a native form, with a clear emphasis on getting older CamelCrusher sessions open and usable again on modern Macs.

## Current Status

The project is working locally on Apple Silicon macOS across all three formats, with verified `VST2` session recall and matching custom UI across the current wrappers.

## Build

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

## More

- Engineering details: [docs/ENGINEERING_GUIDE.md](docs/ENGINEERING_GUIDE.md)
- Release/install notes: [docs/RELEASE_GUIDE.md](docs/RELEASE_GUIDE.md)
- Current project continuity: [docs/CURRENT_HANDOFF.md](docs/CURRENT_HANDOFF.md)

## License

Licensed under the [Apache License 2.0](LICENSE).
