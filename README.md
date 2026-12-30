# VOICER

Sing something, and VOICER plays it back in someone else's voice. It's an Audio Unit plugin
for Mac, and it's free. Everything runs on your own computer, no internet needed.

![VOICER](docs/voicer.png)

## What you need

- A Mac with macOS 12 or later and 2 GB of free space
- Logic Pro, GarageBand, or another DAW that runs Audio Units

## Install

1. Get the installer from [Releases](https://github.com/sisipaatonen/VOICER/releases).
   Pick **Apple-Silicon** for M1 and later, or **Intel** for older Macs.
2. Open it. If macOS blocks it, go to *System Settings → Privacy & Security* and click
   **Open Anyway**.
3. Restart your DAW and put **Voicer RVC** on a vocal track.

## Use

Pick a voice, press **Record**, hit play and sing. Stop, wait a moment, and play it again.

VOICER comes with one voice, STIG. It's fine for demos and memes, but not for music you
release and sell. You can add any RVC voice (`.pth`) or train your own from recordings. Ask
first if it's someone else's voice.

Something broken? Press **Copy log** and paste it into a
[new issue](https://github.com/sisipaatonen/VOICER/issues/new).

## Open source inside

[Applio](https://github.com/IAHispano/Applio) does the voice conversion, and the plugin is
built with [JUCE](https://github.com/juce-framework/JUCE). The rest is listed in
[THIRD_PARTY.md](THIRD_PARTY.md).

## Developers

You need the Xcode Command Line Tools, CMake and [uv](https://docs.astral.sh/uv/).

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j8
engine/build_engine.sh
installer/build_pkg.sh --engine build/engine --build build --voices voices --out dist
```
