#!/usr/bin/env python3
"""Turn the public RVC base model into a loadable voice for automated tests.

It speaks intelligibly, so tests can check real output without anyone's private
voice being in the repository.

Usage: make_test_voice.py <engine dir> <output.pth>
"""

import json
import os
import sys

import torch


def main() -> None:
    engine, output = sys.argv[1], sys.argv[2]
    rvc = os.path.join(engine, "rvc", "rvc")
    state = torch.load(
        os.path.join(rvc, "models", "pretraineds", "hifi-gan", "f0G40k.pth"),
        map_location="cpu",
        weights_only=True,
    )["model"]
    with open(os.path.join(rvc, "configs", "40000.json"), encoding="utf-8") as handle:
        hps = json.load(handle)
    data, model = hps["data"], hps["model"]

    voice = {
        "weight": {k: v.half() for k, v in state.items() if "enc_q" not in k},
        "config": [
            data["filter_length"] // 2 + 1,
            32,
            model["inter_channels"],
            model["hidden_channels"],
            model["filter_channels"],
            model["n_heads"],
            model["n_layers"],
            model["kernel_size"],
            model["p_dropout"],
            model["resblock"],
            model["resblock_kernel_sizes"],
            model["resblock_dilation_sizes"],
            model["upsample_rates"],
            model["upsample_initial_channel"],
            model["upsample_kernel_sizes"],
            model["spk_embed_dim"],
            model["gin_channels"],
            data["sample_rate"],
        ],
        "sr": data["sample_rate"],
        "f0": 1,
        "version": "v2",
        "vocoder": "HiFi-GAN",
    }
    torch.save(voice, output)
    print(f"wrote {output}")


if __name__ == "__main__":
    main()
