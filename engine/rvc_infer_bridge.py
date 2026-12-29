#!/usr/bin/env python3
"""Convert one recording with an RVC voice.

The plugin runs this through run_engine.sh for every take. On failure the last
line of output is "[voicer] error: <reason>", which the plugin shows on screen.
"""

from __future__ import annotations

import argparse
import importlib.machinery
import os
import sys
import traceback
import types

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_RVC_ROOT = os.path.join(os.path.dirname(HERE), "rvc")


def str_to_bool(value: str) -> bool:
    return str(value).strip().lower() in {"1", "true", "yes", "on"}


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rvc_root", default=DEFAULT_RVC_ROOT)
    parser.add_argument("--input_wav", required=True)
    parser.add_argument("--output_wav", required=True)
    parser.add_argument("--pth_path", required=True)
    parser.add_argument("--index_path", default="", help="Optional .index file")
    parser.add_argument("--pitch", type=int, default=0, help="Semitones")
    parser.add_argument("--sid", type=int, default=0, help="Speaker id")
    parser.add_argument("--f0_method", default="rmvpe")
    parser.add_argument("--index_rate", type=float, default=0.75)
    parser.add_argument("--protect", type=float, default=0.33)
    parser.add_argument("--formant_shifting", type=str_to_bool, default=False)
    parser.add_argument("--formant_qfrency", type=float, default=1.0)
    parser.add_argument("--formant_timbre", type=float, default=1.0)
    return parser.parse_args()


def require_file(path: str, what: str) -> None:
    if not os.path.isfile(path):
        raise FileNotFoundError(f"{what} not found: {path}")


def install_faiss_stub() -> None:
    """rvc.infer.pipeline imports faiss even when the index is not used.

    The macOS faiss wheel can crash next to torch (both bring their own OpenMP),
    so conversion never loads the real one unless it is explicitly allowed.
    """
    stub = types.ModuleType("faiss")
    stub.__spec__ = importlib.machinery.ModuleSpec("faiss", loader=None)

    def unavailable(*_args, **_kwargs):
        raise RuntimeError("faiss is disabled during conversion")

    stub.read_index = unavailable  # type: ignore[attr-defined]
    sys.modules["faiss"] = stub


def install_pedalboard_stub() -> None:
    """rvc.infer.infer imports pedalboard for effects that VOICER never uses.

    The engine leaves it out, because it is large and has its own license terms.
    """
    stub = types.ModuleType("pedalboard")
    stub.__spec__ = importlib.machinery.ModuleSpec("pedalboard", loader=None)
    for name in (
        "Pedalboard", "Chorus", "Distortion", "Reverb", "PitchShift", "Limiter",
        "Gain", "Bitcrush", "Clipping", "Compressor", "Delay",
    ):
        setattr(stub, name, None)
    sys.modules["pedalboard"] = stub


def match_input_timing(input_wav: str, converted_wav: str, output_wav: str) -> None:
    """Write the result at the session's sample rate and the take's exact length."""
    import numpy as np
    import soundfile as sf
    import soxr

    info = sf.info(input_wav)
    audio, rate = sf.read(converted_wav, dtype="float32")
    if audio.ndim > 1:
        audio = audio.mean(axis=1)
    if audio.size == 0 or not np.isfinite(audio).all():
        raise RuntimeError("The voice produced no usable audio")
    if rate != info.samplerate:
        audio = soxr.resample(audio, rate, info.samplerate, quality="VHQ")

    if audio.size < info.frames:
        audio = np.pad(audio, (0, info.frames - audio.size))
    sf.write(output_wav, audio[: info.frames], info.samplerate, subtype="FLOAT")


def convert(args: argparse.Namespace) -> None:
    rvc_root = os.path.abspath(args.rvc_root)
    input_wav = os.path.abspath(args.input_wav)
    output_wav = os.path.abspath(args.output_wav)
    pth_path = os.path.abspath(args.pth_path)

    require_file(os.path.join(rvc_root, "rvc", "infer", "infer.py"), "Voice engine")
    require_file(input_wav, "Recording")
    require_file(pth_path, "Voice file")

    index_path = os.path.abspath(args.index_path) if args.index_path else ""
    use_index = (
        bool(index_path)
        and os.path.isfile(index_path)
        and args.index_rate > 0.0
        and (sys.platform != "darwin" or str_to_bool(os.environ.get("VOICER_RVC_ALLOW_FAISS", "")))
    )
    if not use_index:
        install_faiss_stub()
    install_pedalboard_stub()

    # Applio resolves its own files relative to the working directory.
    os.chdir(rvc_root)
    sys.path.insert(0, rvc_root)

    import torch

    print(f"[voicer] python={sys.version.split()[0]} torch={torch.__version__}")

    # A .pth holds a Python pickle. weights_only refuses anything but plain data.
    checkpoint = torch.load(pth_path, map_location="cpu", weights_only=True)
    if not isinstance(checkpoint, dict) or "weight" not in checkpoint or "config" not in checkpoint:
        raise RuntimeError("This .pth is not a finished RVC voice")
    speakers = checkpoint["weight"]["emb_g.weight"].shape[0]
    if not 0 <= args.sid < speakers:
        raise RuntimeError(f"This voice has {speakers} speaker(s), but speaker {args.sid} was requested")
    del checkpoint

    from rvc.infer.infer import VoiceConverter

    converter = VoiceConverter()
    raw_wav = os.path.splitext(output_wav)[0] + ".raw.wav"

    def run(formant: bool) -> bool:
        if os.path.exists(raw_wav):
            os.remove(raw_wav)
        # convert_audio() prints errors instead of raising them, so success is
        # judged by the file it leaves behind.
        converter.convert_audio(
            audio_input_path=input_wav,
            audio_output_path=raw_wav,
            model_path=pth_path,
            index_path=index_path if use_index else "",
            pitch=args.pitch,
            f0_method=args.f0_method,
            index_rate=args.index_rate if use_index else 0.0,
            volume_envelope=1.0,
            protect=args.protect,
            hop_length=128,
            split_audio=False,
            f0_autotune=False,
            clean_audio=False,
            export_format="WAV",
            embedder_model="contentvec",
            # 0 keeps the voice's own rate. Applio would only relabel the file.
            resample_sr=0,
            sid=args.sid,
            formant_shifting=formant,
            formant_qfrency=args.formant_qfrency,
            formant_timbre=args.formant_timbre,
        )
        return os.path.isfile(raw_wav)

    if not run(args.formant_shifting):
        raise RuntimeError("The engine could not convert this take")

    match_input_timing(input_wav, raw_wav, output_wav)
    os.remove(raw_wav)
    print("[voicer] done")


def main() -> int:
    args = parse_args()
    try:
        convert(args)
        return 0
    except Exception as exc:  # pylint: disable=broad-except
        print(traceback.format_exc())
        reason = " ".join(str(exc).split()) or type(exc).__name__
        print(f"[voicer] error: {reason}")
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
