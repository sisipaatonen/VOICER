# VOICER

VOICER is an Audio Unit plugin for macOS that turns a vocal on your track into another
voice. It records a take, converts it in the background, and plays the result back at the
same place on the timeline. Everything runs on your Mac, without an internet connection.

![The VOICER plugin](docs/voicer.png)

## Install

You need a Mac with macOS 12 or later, 2 GB of free disk space, and a DAW that hosts Audio
Units, such as Logic Pro or GarageBand.

1. Download the installer from [Releases](https://github.com/sisipaatonen/VOICER/releases):
   **Apple-Silicon** for M1 and later, **Intel** for older Macs. The Apple menu, *About This
   Mac*, shows which one you have.
2. Open it. While VOICER is in beta, macOS may say it can't verify the developer. Open
   *System Settings → Privacy & Security*, scroll down, and click **Open Anyway**.
3. Restart your DAW and put **Voicer RVC** on a vocal track.

## Use

1. Pick a voice with **Previous** and **Next**, or click its name.
2. Press **Record**, play the part in your DAW, and stop.
3. Wait for the conversion. The first one after installing takes longer.
4. Play the part again to hear the new voice.

**Redo** converts the last take again after you change the voice.

### Add a voice

**Add voice** imports any RVC voice, a `.pth` file. **Make voice** opens Model Maker, which
trains a new voice from a folder of recordings. Ten minutes or more of clean recordings of
one person works best.

A voice model copies a specific person. Only train on recordings you have the right to use,
and ask people before you make or share a model of their voice.

## Report a problem

Press **Copy log** in the plugin or in Model Maker, and paste the text into a
[new issue](https://github.com/sisipaatonen/VOICER/issues/new). The log contains your Mac
model, DAW, settings and the last conversion. It contains no audio.

## Build it yourself

You only need this to change VOICER. Install the Xcode Command Line Tools, CMake, and
[uv](https://docs.astral.sh/uv/).

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j8
```

```bash
engine/build_engine.sh
```

```bash
installer/build_pkg.sh --engine build/engine --build build --voices voices --out dist
```

| Folder | Contents |
| --- | --- |
| `src`, `include` | The plugin |
| `tools` | Model Maker |
| `engine` | Builds the bundled Python engine, and the scripts the plugin runs in it |
| `installer` | Builds the installer |
| `tests` | A small test DAW that records, converts and plays through the plugin |

GitHub Actions builds both installers for every push. It then installs them on clean Macs,
validates the plugin, and converts real speech with it.

### Release a version

1. Attach the voices to include (`.pth` files) to the release with the tag `voices`.
2. Change `VERSION` and push to `main`. When every test passes, Actions prepares a draft
   release with both installers. Only people with write access see it.
3. Try the installer, read the draft, and publish it. GitHub adds the tag.

To sign the installer, add these repository secrets: `APPLE_CERTIFICATES_P12` (base64, with
the Developer ID Application and Installer certificates), `APPLE_CERTIFICATES_PASSWORD`,
`DEVELOPER_ID_APPLICATION`, `DEVELOPER_ID_INSTALLER`, `NOTARY_KEY_P8`, `NOTARY_KEY_ID` and
`NOTARY_ISSUER`.

## Licenses

You can use VOICER for commercial work. The voice engine is
[Applio](https://github.com/IAHispano/Applio), which has the MIT license.
[THIRD_PARTY.md](THIRD_PARTY.md) lists everything VOICER contains.

The owner of the STIG voice allows you to use it in music, including music you release and
sell.
