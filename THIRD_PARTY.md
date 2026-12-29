# Third-party software in VOICER

| Component | Used for | License |
| --- | --- | --- |
| [rvc-cli](https://github.com/blaisewf/rvc-cli) by blaisewf | Voice conversion and training | CC BY-NC 4.0 (**non-commercial**) |
| [JUCE 8](https://juce.com) | Plugin and Model Maker | AGPLv3 or the JUCE 8 licence |
| [ContentVec](https://github.com/auspicious3000/contentvec) | Speech features | MIT |
| [RMVPE](https://github.com/Dream-High/RMVPE) | Pitch detection | Apache 2.0 |
| [Applio](https://github.com/IAHispano/Applio) model files | Base models for training | MIT |
| [PyTorch](https://pytorch.org) | Runs the models | BSD 3-Clause |
| [Pedalboard](https://github.com/spotify/pedalboard) by Spotify | Imported by rvc-cli | GPLv3 |
| [Python](https://www.python.org), packaged by [python-build-standalone](https://github.com/astral-sh/python-build-standalone) | Runs the engine | PSF |
| [Geist](https://vercel.com/font) | Typeface | SIL Open Font License 1.1 |
| [Phosphor Icons](https://phosphoricons.com) | Icons | MIT |

The licenses of the other Python packages are inside the installed engine, in
`/Library/Application Support/VOICER/engine/python/lib/python3.11/site-packages`.

VOICER changes nothing in rvc-cli's code. Because of its license, VOICER may be shared
for free but not sold while it contains rvc-cli.
