#!/usr/bin/env python3
"""Build a fast-ish RVC profile model via short training.

This is a practical compromise for Apple Silicon:
- uses normal RVC training/inference-compatible .pth output
- limits epochs so total time is usually under ~2 hours for moderate datasets
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import traceback
from datetime import datetime, timezone


def default_rvc_root() -> str:
    script_dir = os.path.dirname(os.path.abspath(__file__))
    project_root = os.path.dirname(script_dir)
    return os.path.join(project_root, ".tmp", "rvc-cli")


def default_train_bridge() -> str:
    script_dir = os.path.dirname(os.path.abspath(__file__))
    return os.path.join(script_dir, "rvc_train_bridge.py")


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Quick-train RVC profile builder for Voicer")
    parser.add_argument("--dataset_path", required=True, help="Folder with source audio")
    parser.add_argument("--model_name", required=True, help="Output model name")
    parser.add_argument("--models_dir", required=True, help="Destination models directory")
    parser.add_argument("--rvc_root", default=default_rvc_root(), help="rvc-cli repository root")
    parser.add_argument("--python_exe", default=sys.executable or "python3", help="Python executable")
    parser.add_argument("--sample_rate", type=int, choices=[32000, 40000, 48000], default=40000)
    parser.add_argument("--epochs", type=int, default=12, help="Quick profile training epochs")
    parser.add_argument("--batch_size", type=int, default=4)
    parser.add_argument("--gpu", default="auto", help="GPU id, e.g. 0, '-' for CPU, or 'auto'")
    parser.add_argument("--f0_method", default="rmvpe", choices=["rmvpe", "crepe", "crepe-tiny"])
    parser.add_argument("--index_algorithm", default="Auto", choices=["Auto", "Faiss", "KMeans"])
    parser.add_argument("--cpu_cores", type=int, default=max(1, (os.cpu_count() or 4) // 2))
    parser.add_argument("--skip_prerequisites", action="store_true")
    parser.add_argument("--log_file", default="", help="Optional log file path")
    parser.add_argument("--train_bridge", default=default_train_bridge(), help="Path to rvc_train_bridge.py")
    return parser.parse_args()


def write_profile_metadata(
    metadata_path: str,
    model_name: str,
    dataset_path: str,
    sample_rate: int,
    f0_method: str,
    index_algorithm: str,
    epochs: int,
    batch_size: int,
) -> None:
    payload = {
        "format": "voicer_rvc_profile_v1",
        "model_name": model_name,
        "created_utc": datetime.now(timezone.utc).isoformat(),
        "dataset_path": dataset_path,
        "sample_rate": sample_rate,
        "f0_method": f0_method,
        "index_algorithm": index_algorithm,
        "mode": "quick_train_profile",
        "profile_epochs": epochs,
        "profile_batch_size": batch_size,
    }
    with open(metadata_path, "w", encoding="utf-8") as handle:
        json.dump(payload, handle, indent=2)


def main() -> int:
    args = parse_args()

    try:
        dataset_path = os.path.abspath(args.dataset_path)
        models_dir = os.path.abspath(args.models_dir)
        rvc_root = os.path.abspath(args.rvc_root)
        train_bridge = os.path.abspath(args.train_bridge)
        log_file = os.path.abspath(args.log_file) if args.log_file else ""
        model_name = args.model_name.strip()

        if not model_name:
            raise ValueError("model_name is empty")
        if not os.path.isdir(dataset_path):
            raise FileNotFoundError(f"dataset_path not found: {dataset_path}")
        if not os.path.isdir(rvc_root):
            raise FileNotFoundError(f"rvc_root not found: {rvc_root}")
        if not os.path.isfile(train_bridge):
            raise FileNotFoundError(f"train_bridge not found: {train_bridge}")

        os.makedirs(models_dir, exist_ok=True)
        print(f"[voicer] quick profile build for '{model_name}'")
        print(f"[voicer] epochs={max(1, args.epochs)} batch_size={max(1, args.batch_size)}")

        command = [
            args.python_exe,
            train_bridge,
            "--dataset_path",
            dataset_path,
            "--model_name",
            model_name,
            "--models_dir",
            models_dir,
            "--rvc_root",
            rvc_root,
            "--sample_rate",
            str(args.sample_rate),
            "--epochs",
            str(max(1, args.epochs)),
            "--batch_size",
            str(max(1, args.batch_size)),
            "--gpu",
            args.gpu,
            "--f0_method",
            args.f0_method,
            "--index_algorithm",
            args.index_algorithm,
            "--cpu_cores",
            str(max(1, args.cpu_cores)),
        ]
        if args.skip_prerequisites:
            command.append("--skip_prerequisites")
        if log_file:
            command.extend(["--log_file", log_file])

        print(f"[voicer] running: {' '.join(command)}")
        proc = subprocess.run(command, text=True, check=False)
        if proc.returncode != 0:
            raise RuntimeError(f"quick profile training failed with exit code {proc.returncode}")

        pth_path = os.path.join(models_dir, f"{model_name}.pth")
        index_path = os.path.join(models_dir, f"{model_name}.index")
        if not os.path.isfile(pth_path) or not os.path.isfile(index_path):
            raise FileNotFoundError(
                "quick profile output missing:\n"
                f"{pth_path}\n{index_path}"
            )

        meta_path = os.path.join(models_dir, f"{model_name}.rvc_profile.json")
        write_profile_metadata(
            meta_path,
            model_name=model_name,
            dataset_path=dataset_path,
            sample_rate=args.sample_rate,
            f0_method=args.f0_method,
            index_algorithm=args.index_algorithm,
            epochs=max(1, args.epochs),
            batch_size=max(1, args.batch_size),
        )

        print("[voicer] quick profile build completed")
        print(f"[voicer] pth={pth_path}")
        print(f"[voicer] index={index_path}")
        print(f"[voicer] metadata={meta_path}")
        return 0

    except Exception as exc:  # pylint: disable=broad-except
        print(f"[voicer] quick profile build failed: {exc}")
        print(traceback.format_exc())
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
