# models/

Trained voice models are **not** included in this repository.

VOICER works with RVC voice models that you create yourself using the included
*Voicer Model Maker* app (or bring your own RVC `.pth` + `.index` pair). At runtime the
plugin looks for models in `~/Documents/VOICER/models`.

To make one:

1. Build the project (see [../README.md](../README.md)).
2. Open *Voicer Model Maker*.
3. Point it at a folder of source vocal audio, name the model, and train.

Only train on audio you have the rights to, and don't distribute a model of someone's
voice without their consent.
