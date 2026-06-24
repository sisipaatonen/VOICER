#!/usr/bin/env python3
"""Run one-shot RVC inference from a .pth/.index model.

This is used by the Voicer plugin for offline transfer rendering.
"""

from __future__ import annotations

import argparse
import importlib.machinery
import os
import sys
import traceback
import types


def str_to_bool(value: str) -> bool:
    return str(value).strip().lower() in {"1", "true", "yes", "on"}


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="RVC inference bridge for Voicer plugin")
    parser.add_argument("--rvc_root", required=True, help="Path to rvc-cli repository root")
    parser.add_argument("--input_wav", required=True, help="Input wav path")
    parser.add_argument("--output_wav", required=True, help="Output wav path")
    parser.add_argument("--pth_path", required=True, help="RVC model .pth path")
    parser.add_argument("--index_path", required=True, help="RVC index .index path")
    parser.add_argument("--sample_rate", type=int, default=44100, help="Output sample rate")
    parser.add_argument("--pitch", type=int, default=0, help="Pitch shift in semitones")
    parser.add_argument("--sid", type=int, default=0, help="Speaker id")
    parser.add_argument("--f0_method", default="rmvpe", help="F0 extraction method")
    parser.add_argument("--index_rate", type=float, default=0.75, help="Index blend amount")
    parser.add_argument("--protect", type=float, default=0.33, help="Consonant protection")
    parser.add_argument("--formant_shifting", type=str_to_bool, default=False, help="Enable mild formant shift")
    parser.add_argument("--formant_qfrency", type=float, default=1.0, help="Formant quefrency factor")
    parser.add_argument("--formant_timbre", type=float, default=1.0, help="Formant timbre factor")
    parser.add_argument("--embedder_model", default="contentvec", help="Embedder model name")
    parser.add_argument("--embedder_model_custom", default="", help="Custom embedder path")
    return parser.parse_args()


def require_path(path: str, what: str, must_be_dir: bool = False) -> None:
    if must_be_dir:
        ok = os.path.isdir(path)
    else:
        ok = os.path.isfile(path)
    if not ok:
        raise FileNotFoundError(f"{what} not found: {path}")


def main() -> int:
    args = parse_args()

    try:
        require_path(args.rvc_root, "rvc_root", must_be_dir=True)
        require_path(args.input_wav, "input_wav")
        require_path(args.pth_path, "pth model")
        require_path(args.index_path, "index file")

        os.chdir(args.rvc_root)
        if args.rvc_root not in sys.path:
            sys.path.insert(0, args.rvc_root)

        print(f"[voicer] python_exe={sys.executable}")
        effective_index_rate = float(args.index_rate)
        if (
            sys.platform == "darwin"
            and effective_index_rate > 0.0
            and os.environ.get("VOICER_RVC_ALLOW_FAISS", "").strip().lower()
            not in {"1", "true", "yes"}
        ):
            # macOS faiss wheels are unstable in some setups and can segfault during search.
            # Disable index retrieval by default to keep conversion reliable.
            print(
                "[voicer] disabling FAISS index retrieval on macOS for stability "
                "(index_rate -> 0.0). Set VOICER_RVC_ALLOW_FAISS=1 to override."
            )
            effective_index_rate = 0.0

        # rvc.infer.pipeline imports `faiss` at module load time even when
        # index retrieval is disabled (index_rate == 0).  On macOS the
        # faiss-cpu wheel can segfault during inference even if the import
        # itself succeeds — so we always inject a lightweight stub when
        # index retrieval is off (the default on macOS).  Real faiss is
        # only needed by the *training* bridge (rvc_train_bridge.py).
        use_faiss_stub = effective_index_rate == 0.0

        if not use_faiss_stub:
            try:
                import faiss  # type: ignore  # noqa: F401
            except ModuleNotFoundError:
                raise RuntimeError(
                    "Missing Python module 'faiss' while index retrieval is enabled. "
                    "Install with: "
                    f"{sys.executable} -m pip install faiss-cpu"
                ) from None

        if use_faiss_stub:
            faiss_stub = types.ModuleType("faiss")
            faiss_stub.__spec__ = importlib.machinery.ModuleSpec(  # type: ignore[attr-defined]
                "faiss", loader=None
            )

            def _faiss_unavailable(*_args, **_kwargs):
                raise RuntimeError(
                    "faiss module not available during inference (stub active)"
                )

            faiss_stub.read_index = _faiss_unavailable  # type: ignore[attr-defined]
            sys.modules["faiss"] = faiss_stub
            print(
                "[voicer] using faiss stub for inference stability (index_rate=0)."
            )

        try:
            from rvc.infer.infer import VoiceConverter
        except ModuleNotFoundError as exc:
            missing = exc.name or "unknown"
            raise RuntimeError(
                "Missing Python module "
                f"'{missing}' in interpreter '{sys.executable}'. "
                f"Install with: {sys.executable} -m pip install {missing}"
            ) from exc

        os.makedirs(os.path.dirname(os.path.abspath(args.output_wav)), exist_ok=True)

        vc = VoiceConverter()

        def run_convert(formant_enabled: bool) -> None:
            vc.convert_audio(
                audio_input_path=args.input_wav,
                audio_output_path=args.output_wav,
                model_path=args.pth_path,
                index_path=args.index_path,
                pitch=args.pitch,
                f0_method=args.f0_method,
                index_rate=effective_index_rate,
                volume_envelope=1.0,
                protect=args.protect,
                hop_length=128,
                split_audio=False,
                f0_autotune=False,
                clean_audio=False,
                clean_strength=0.5,
                export_format="WAV",
                embedder_model=args.embedder_model,
                embedder_model_custom=args.embedder_model_custom or None,
                post_process=False,
                resample_sr=args.sample_rate,
                sid=args.sid,
                formant_shifting=formant_enabled,
                formant_qfrency=args.formant_qfrency,
                formant_timbre=args.formant_timbre,
            )

        try:
            run_convert(args.formant_shifting)
        except Exception as exc:
            if not args.formant_shifting:
                raise

            print(f"[voicer] formant run failed ({exc}); retrying without formant shift")
            run_convert(False)

        require_path(args.output_wav, "output_wav")
        print(f"[voicer] inference completed: {args.output_wav}")
        return 0

    except Exception as exc:  # pylint: disable=broad-except
        print(f"[voicer] inference failed: {exc}")
        print(traceback.format_exc())
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
