# VOICER

Voice conversion plugin. Audio Unit, macOS. Records the track, swaps the voice, plays the
result back in sync. Runs locally. No cloud, no account. Free.

![VOICER](docs/voicer.png)

## Requirements

- macOS 12+, Apple Silicon or Intel
- 2 GB disk
- DAW with Audio Unit support

## Install

1. Download `.pkg` from [Releases](https://github.com/sisipaatonen/VOICER/releases).
   `Apple-Silicon` = M1 and later. `Intel` = the rest.
2. Run it. If macOS blocks it: *System Settings → Privacy & Security → Open Anyway*.
3. Restart DAW. Insert **Voicer RVC**.

## Use

1. **Voice**: pick one.
2. **Record**, start playback, stop.
3. Wait for conversion. Play.

One voice per instance. Reads RVC models (`.pth`). Trains new ones from recordings with the
bundled Model Maker. Someone else's voice: get permission.

STIG voice included. Demos and memes: yes. Music you release and sell: no.

Bugs: **Copy log**, paste to [Issues](https://github.com/sisipaatonen/VOICER/issues/new).

## Built with

[Applio](https://github.com/IAHispano/Applio) (RVC), [PyTorch](https://pytorch.org),
[JUCE](https://github.com/juce-framework/JUCE). Licenses: [THIRD_PARTY.md](THIRD_PARTY.md).

## Build

Needs Xcode Command Line Tools, CMake, [uv](https://docs.astral.sh/uv/).

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j8
engine/build_engine.sh
installer/build_pkg.sh --engine build/engine --build build --voices voices --out dist
```
