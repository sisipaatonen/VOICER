# VOICER

VOICER is an **RVC-based voice-conversion Audio Unit plugin for macOS**. You train a
voice model from audio you provide, then use the plugin in your DAW to convert a
performance into that voice — i.e. replace one voice with another. It comes with a
companion *Voicer Model Maker* app for building the models and a small Python bridge
that runs the actual RVC training and inference.

(RVC = Retrieval-based Voice Conversion, the neural voice-cloning approach this is built on.)

---

## ⚠️ Shared as-is — bring your own coding assistant

I built this on my own Mac, and I'll be honest: I've had a hard time getting it to
build and run cleanly on *other* machines. I'm sharing the complete source so you can
get it working on your own setup.

**The intended path:** clone the repo and point your own coding assistant
(Claude Code, Cursor, Copilot, etc.) at it. Ask it to get the project building and
running on your machine — it can read the CMake config, the Python bridge, and the
installer scripts and adapt paths, dependency versions, and code-signing to your
environment. Treat the build notes below as a **starting point, not a guarantee**.

**No trained voice models are included** — you create your own (see below).

---

## What's in here

- **`Voicer RVC`** — the AU plugin + a Standalone build (JUCE 8.0.6, fetched automatically by CMake)
- **`Voicer Model Maker`** — companion app for creating voice models (`tools/ModelMakerMain.cpp`)
- **Python RVC bridge** — `tools/rvc_*_bridge.py`, drives training and inference
- **Installer scripts** — `installer/` (DMG/PKG builders and a one-shot `install.sh`)

## Build (starting point)

Prerequisites: macOS, Xcode Command Line Tools, CMake. JUCE is downloaded automatically.

```bash
SDK=$(xcrun --show-sdk-path)
CPLUS_INCLUDE_PATH="$SDK/usr/include/c++/v1" cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
CPLUS_INCLUDE_PATH="$SDK/usr/include/c++/v1" cmake --build build --config Release
```

This produces the AU at `~/Library/Audio/Plug-Ins/Components/Voicer RVC.component` and the
Model Maker app under `build/`. There's also `installer/install.sh`, which builds, installs,
and sets up the Python runtime in one go.

## RVC training / inference setup

The neural path uses a local Python runtime + `rvc-cli`, driven by the bridge scripts in
`tools/`. `tools/ensure_python_runtime.sh` bootstraps a local Python (Miniforge) with
torch / faiss / etc., and the first training run may download RVC base models. **This is the
part most likely to need adapting per machine** — a good first thing to hand to your assistant.

## Create a voice model

1. Open the *Voicer Model Maker* app.
2. Select a folder of source vocal audio and give the model a name.
3. Choose a fast profile or full RVC training. Models are written to `~/Documents/VOICER/models`.

## Use it in your DAW

Insert *Voicer RVC* on a vocal track, load your model, start the transfer, and play.
(Built and used in Logic Pro; other AU hosts should work but aren't tested.)

## A note on voices & consent

RVC clones a *specific* person's voice. Only train on audio you have the right to use, and
please don't create or share a model of someone's voice without their consent.

## Credit / license

Built with [JUCE](https://juce.com) — see JUCE's licensing for distribution terms.
Shared with friends for personal and educational tinkering.
