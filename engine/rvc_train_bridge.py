#!/usr/bin/env python3
"""Train an RVC model from a dataset and export plugin-loadable files.

Outputs:
- <models_dir>/<model_name>.pth
- <models_dir>/<model_name>.index
"""

from __future__ import annotations

import argparse
import glob
import os
import shutil
import subprocess
import sys
import traceback


def default_rvc_root() -> str:
    engine_dir = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    return os.path.join(engine_dir, "rvc")


def prepare_workspace(rvc_root: str, workspace: str) -> str:
    """Copy rvc-cli to a writable folder and return its path.

    rvc-cli writes its logs and checkpoints next to its own code, but the
    installed engine is read-only. The large base models are linked, not copied.
    """
    root = os.path.join(workspace, "rvc-cli")
    if os.path.isdir(root):
        # Left over from an earlier VOICER version or training run.
        shutil.rmtree(root)
    shutil.copytree(
        rvc_root,
        root,
        ignore=lambda folder, _names: (
            {"models"} if folder == os.path.join(rvc_root, "rvc") else set()
        ),
    )
    os.symlink(os.path.join(rvc_root, "rvc", "models"), os.path.join(root, "rvc", "models"))
    return root


def prepare_dataset(source: str, destination: str) -> int:
    """Collect the recordings in one flat folder and return how many there are.

    rvc-cli silently ignores every format except these, so the others that Mac
    users commonly have are converted first.
    """
    readable = {".wav", ".flac", ".mp3", ".ogg"}
    convertible = {".aif", ".aiff", ".m4a", ".caf"}
    os.makedirs(destination)
    count = 0
    for folder, _dirs, names in os.walk(source):
        for name in sorted(names):
            path = os.path.join(folder, name)
            extension = os.path.splitext(name)[1].lower()
            if name.startswith(".") or extension not in readable | convertible:
                continue
            target = os.path.join(destination, f"{count:05d}")
            if extension in readable:
                os.symlink(path, target + extension)
            else:
                subprocess.run(
                    ["/usr/bin/afconvert", "-f", "WAVE", "-d", "LEI24", path, target + ".wav"],
                    check=True,
                )
            count += 1
    return count


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="RVC training bridge for Voicer Model Maker")
    parser.add_argument("--dataset_path", required=True, help="Folder with source audio")
    parser.add_argument("--model_name", required=True, help="Model name")
    parser.add_argument("--models_dir", required=True, help="Destination models directory")
    parser.add_argument("--rvc_root", default=default_rvc_root(), help="Installed rvc-cli folder")
    parser.add_argument("--workspace", required=True, help="Writable folder for training files")
    parser.add_argument("--python_exe", default=sys.executable or "python3", help="Python executable")
    parser.add_argument("--sample_rate", type=int, choices=[32000, 40000, 48000], default=40000)
    parser.add_argument("--epochs", type=int, default=250)
    parser.add_argument("--batch_size", type=int, default=4)
    parser.add_argument("--gpu", default="auto", help="GPU id, e.g. 0, '-' for CPU, or 'auto'")
    parser.add_argument("--f0_method", default="rmvpe", choices=["rmvpe", "crepe", "crepe-tiny"])
    parser.add_argument("--index_algorithm", default="Auto", choices=["Auto", "Faiss", "KMeans"])
    parser.add_argument("--cpu_cores", type=int, default=max(1, (os.cpu_count() or 4) // 2))
    parser.add_argument("--log_file", default="", help="Optional log file path")
    return parser.parse_args()


def run_command(cmd: list[str], cwd: str, log_handle=None) -> tuple[int, str]:
    header = f"[voicer] running: {' '.join(cmd)}"
    if log_handle is not None:
        log_handle.write(header + "\n")
        log_handle.flush()
    else:
        print(header)

    if log_handle is not None:
        proc = subprocess.Popen(
            cmd,
            cwd=cwd,
            stdout=log_handle,
            stderr=subprocess.STDOUT,
            text=True,
            bufsize=1,
        )
        proc.wait()
        log_handle.flush()
        return proc.returncode, ""

    proc = subprocess.Popen(
        cmd,
        cwd=cwd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
    )
    lines: list[str] = []
    assert proc.stdout is not None
    for line in proc.stdout:
        line = line.rstrip("\n")
        lines.append(line)
        print(line)
    proc.wait()
    return proc.returncode, "\n".join(lines)


def tail(text: str, max_chars: int = 2200) -> str:
    if len(text) <= max_chars:
        return text
    return text[-max_chars:]


def read_log_tail(log_file: str, max_chars: int = 2200) -> str:
    if not log_file or not os.path.isfile(log_file):
        return ""
    with open(log_file, "r", encoding="utf-8", errors="ignore") as handle:
        return tail(handle.read(), max_chars)


def publish(source: str, destination: str) -> None:
    folder, name = os.path.split(destination)
    partial = os.path.join(folder, f".{name}.partial")
    shutil.copyfile(source, partial)
    os.replace(partial, destination)


def pick_latest(paths: list[str]) -> str | None:
    if not paths:
        return None
    paths = [p for p in paths if os.path.isfile(p)]
    if not paths:
        return None
    paths.sort(key=lambda p: os.path.getmtime(p), reverse=True)
    return paths[0]


def count_files(directory: str, pattern: str) -> int:
    if not os.path.isdir(directory):
        return 0
    return len(glob.glob(os.path.join(directory, pattern)))


def count_lines(path: str) -> int:
    if not os.path.isfile(path):
        return 0
    with open(path, "r", encoding="utf-8", errors="ignore") as handle:
        return sum(1 for _ in handle)


def locate_index_file(exp_dir: str, model_name: str) -> str | None:
    direct = os.path.join(exp_dir, f"{model_name}.index")
    if os.path.isfile(direct):
        return direct
    return pick_latest(glob.glob(os.path.join(exp_dir, "*.index")))


def python_has_cuda(python_exe: str) -> bool:
    probe = subprocess.run(
        [
            python_exe,
            "-c",
            "import torch,sys;sys.stdout.write('1' if torch.cuda.is_available() else '0')",
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    return probe.returncode == 0 and probe.stdout.strip() == "1"


def pretrained_g_path(rvc_root: str, sample_rate: int) -> str:
    suffix = {32000: "32k", 40000: "40k", 48000: "48k"}[sample_rate]
    return os.path.join(
        rvc_root,
        "rvc",
        "models",
        "pretraineds",
        "hifi-gan",
        f"f0G{suffix}.pth",
    )


def pretrained_d_path(rvc_root: str, sample_rate: int) -> str:
    suffix = {32000: "32k", 40000: "40k", 48000: "48k"}[sample_rate]
    return os.path.join(
        rvc_root,
        "rvc",
        "models",
        "pretraineds",
        "hifi-gan",
        f"f0D{suffix}.pth",
    )


def training_prerequisites_ready(rvc_root: str, sample_rate: int) -> bool:
    required = [
        pretrained_g_path(rvc_root, sample_rate),
        pretrained_d_path(rvc_root, sample_rate),
        os.path.join(rvc_root, "rvc", "models", "predictors", "rmvpe.pt"),
        os.path.join(rvc_root, "rvc", "models", "embedders", "contentvec", "config.json"),
        os.path.join(rvc_root, "rvc", "models", "embedders", "contentvec", "pytorch_model.bin"),
    ]
    return all(os.path.isfile(path) for path in required)


def main() -> int:
    args = parse_args()
    log_handle = None
    log_file = ""

    try:
        dataset_path = os.path.abspath(args.dataset_path)
        models_dir = os.path.abspath(args.models_dir)
        rvc_root = os.path.abspath(args.rvc_root)
        model_name = args.model_name.strip()
        log_file = os.path.abspath(args.log_file) if args.log_file else ""

        if not model_name:
            raise ValueError("model_name is empty")
        if not os.path.isdir(dataset_path):
            raise FileNotFoundError(f"dataset_path not found: {dataset_path}")
        if not os.path.isdir(rvc_root):
            raise FileNotFoundError(f"rvc_root not found: {rvc_root}")

        rvc_cli = os.path.join(rvc_root, "rvc_cli.py")
        if not os.path.isfile(rvc_cli):
            raise FileNotFoundError(f"rvc_cli.py not found: {rvc_cli}")

        os.makedirs(models_dir, exist_ok=True)
        if not training_prerequisites_ready(rvc_root, args.sample_rate):
            raise FileNotFoundError(
                "The base models are missing. Run the VOICER installer again."
            )

        rvc_root = prepare_workspace(rvc_root, os.path.abspath(args.workspace))
        rvc_cli = os.path.join(rvc_root, "rvc_cli.py")

        recordings = prepare_dataset(dataset_path, os.path.join(rvc_root, "dataset"))
        if recordings == 0:
            raise FileNotFoundError(f"no recordings found in {dataset_path}")
        print(f"[voicer] recordings: {recordings}")
        dataset_path = os.path.join(rvc_root, "dataset")

        if log_file:
            log_dir = os.path.dirname(log_file)
            if log_dir:
                os.makedirs(log_dir, exist_ok=True)
            log_handle = open(log_file, "w", encoding="utf-8")
            print(f"[voicer] log_file={log_file}")

        has_cuda = python_has_cuda(args.python_exe)
        if args.gpu == "auto":
            extract_gpu = "0" if has_cuda else "-"
            train_gpu = "0" if has_cuda else "0"
        else:
            train_gpu = str(args.gpu)
            extract_gpu = str(args.gpu)
            if extract_gpu != "-" and not has_cuda:
                warning = "[voicer] CUDA is not available; forcing extraction to CPU (--gpu -)."
                if log_handle is not None:
                    log_handle.write(warning + "\n")
                    log_handle.flush()
                else:
                    print(warning)
                extract_gpu = "-"

        code, logs = run_command(
            [
                args.python_exe,
                rvc_cli,
                "preprocess",
                "--model_name",
                model_name,
                "--dataset_path",
                dataset_path,
                "--sample_rate",
                str(args.sample_rate),
                "--cpu_cores",
                str(max(1, args.cpu_cores)),
                "--cut_preprocess",
                "Automatic",
                "--process_effects",
                "false",
                "--noise_reduction",
                "false",
                "--noise_reduction_strength",
                "0.7",
                "--chunk_len",
                "3.0",
                "--overlap_len",
                "0.3",
            ],
            cwd=rvc_root,
            log_handle=log_handle,
        )
        if code != 0:
            snippet = tail(logs) if logs else read_log_tail(log_file)
            raise RuntimeError(f"preprocess step failed\n{snippet}")

        exp_dir = os.path.join(rvc_root, "logs", model_name)
        if not os.path.isdir(exp_dir):
            raise FileNotFoundError(f"training log dir not found after preprocess: {exp_dir}")

        def run_extract_step(gpu_value: str) -> tuple[int, str]:
            return run_command(
                [
                    args.python_exe,
                    rvc_cli,
                    "extract",
                    "--model_name",
                    model_name,
                    "--f0_method",
                    args.f0_method,
                    "--hop_length",
                    "128",
                    "--cpu_cores",
                    str(max(1, args.cpu_cores)),
                    "--gpu",
                    gpu_value,
                    "--sample_rate",
                    str(args.sample_rate),
                    "--embedder_model",
                    "contentvec",
                    "--include_mutes",
                    "2",
                ],
                cwd=rvc_root,
                log_handle=log_handle,
            )

        code, logs = run_extract_step(extract_gpu)
        if code != 0:
            snippet = tail(logs) if logs else read_log_tail(log_file)
            raise RuntimeError(f"extract step failed\n{snippet}")

        def extraction_counts() -> tuple[int, int, int, int]:
            extracted_count = count_files(os.path.join(exp_dir, "extracted"), "*.npy")
            f0_count = count_files(os.path.join(exp_dir, "f0"), "*.npy")
            f0_voiced_count = count_files(os.path.join(exp_dir, "f0_voiced"), "*.npy")
            filelist_count = count_lines(os.path.join(exp_dir, "filelist.txt"))
            return extracted_count, f0_count, f0_voiced_count, filelist_count

        extracted_count, f0_count, f0_voiced_count, filelist_count = extraction_counts()
        if (extracted_count == 0 or f0_count == 0 or f0_voiced_count == 0 or filelist_count == 0) and extract_gpu != "-":
            retry_note = "[voicer] Extract produced empty features on GPU path; retrying extract on CPU (--gpu -)."
            if log_handle is not None:
                log_handle.write(retry_note + "\n")
                log_handle.flush()
            else:
                print(retry_note)

            code, logs = run_extract_step("-")
            if code != 0:
                snippet = tail(logs) if logs else read_log_tail(log_file)
                raise RuntimeError(f"extract CPU retry failed\n{snippet}")
            extracted_count, f0_count, f0_voiced_count, filelist_count = extraction_counts()

        if extracted_count == 0 or f0_count == 0 or f0_voiced_count == 0 or filelist_count == 0:
            raise RuntimeError(
                "extract completed but produced no usable features.\n"
                f"extracted={extracted_count}, f0={f0_count}, f0_voiced={f0_voiced_count}, filelist_lines={filelist_count}\n"
                "This usually means extractor worker failures (often CUDA path on non-CUDA systems). "
                "Check the full log and retry with --gpu -."
            )

        code, logs = run_command(
            [
                args.python_exe,
                rvc_cli,
                "train",
                "--model_name",
                model_name,
                "--save_every_epoch",
                "10",
                "--save_only_latest",
                "true",
                "--save_every_weights",
                "true",
                "--total_epoch",
                str(max(1, args.epochs)),
                "--sample_rate",
                str(args.sample_rate),
                "--batch_size",
                str(max(1, args.batch_size)),
                "--gpu",
                train_gpu,
                "--pretrained",
                "true",
                "--overtraining_detector",
                "true",
                "--overtraining_threshold",
                "30",
                "--cleanup",
                "false",
                "--cache_data_in_gpu",
                "false",
                "--index_algorithm",
                args.index_algorithm,
            ],
            cwd=rvc_root,
            log_handle=log_handle,
        )
        train_failed = code != 0
        train_failure_snippet = ""
        if train_failed:
            train_failure_snippet = tail(logs) if logs else read_log_tail(log_file)
            note = (
                "[voicer] train command returned non-zero; attempting checkpoint/index recovery from logs dir."
            )
            if log_handle is not None:
                log_handle.write(note + "\n")
                log_handle.flush()
            else:
                print(note)

        if not os.path.isdir(exp_dir):
            raise FileNotFoundError(f"training log dir not found: {exp_dir}")

        pth_candidates = glob.glob(os.path.join(exp_dir, f"{model_name}_*best_epoch.pth"))
        if not pth_candidates:
            pth_candidates = glob.glob(os.path.join(exp_dir, f"{model_name}_*e_*s*.pth"))
        if not pth_candidates:
            pth_candidates = [
                p
                for p in glob.glob(os.path.join(exp_dir, "*.pth"))
                if not os.path.basename(p).startswith("G_")
                and not os.path.basename(p).startswith("D_")
            ]
        pth_src = pick_latest(pth_candidates)
        if not pth_src:
            if train_failed:
                raise RuntimeError(f"train step failed\n{train_failure_snippet}")
            raise FileNotFoundError(f"could not locate trained .pth in {exp_dir}")

        index_src = locate_index_file(exp_dir, model_name) or ""
        if not index_src:
            def run_index(index_algorithm: str) -> tuple[int, str]:
                return run_command(
                    [
                        args.python_exe,
                        rvc_cli,
                        "index",
                        "--model_name",
                        model_name,
                        "--index_algorithm",
                        index_algorithm,
                    ],
                    cwd=rvc_root,
                    log_handle=log_handle,
                )

            index_code, index_logs = run_index(args.index_algorithm)
            index_src = locate_index_file(exp_dir, model_name) or ""

            if (index_code != 0 or not index_src) and args.index_algorithm != "KMeans":
                fallback_note = (
                    "[voicer] primary index build failed or produced no file; retrying with KMeans."
                )
                if log_handle is not None:
                    log_handle.write(fallback_note + "\n")
                    log_handle.flush()
                else:
                    print(fallback_note)
                index_code, index_logs = run_index("KMeans")
                index_src = locate_index_file(exp_dir, model_name) or ""

            if not index_src:
                # Conversion works without an index, so keep the trained voice.
                print("[voicer] no index was built; exporting the voice without one")
                print(tail(index_logs) if index_logs else read_log_tail(log_file))

        pth_dst = os.path.join(models_dir, f"{model_name}.pth")
        index_dst = os.path.join(models_dir, f"{model_name}.index")
        # The plugin watches this folder, so each file has to appear complete, and
        # the .pth last.
        if index_src:
            publish(index_src, index_dst)
        publish(pth_src, pth_dst)
        # Checkpoints take gigabytes and are useless once the voice is exported.
        shutil.rmtree(rvc_root, ignore_errors=True)

        if train_failed:
            print("[voicer] training partially recovered from checkpoints")
            print(f"[voicer] original train failure tail:\n{train_failure_snippet}")
        else:
            print("[voicer] training completed")
        print(f"[voicer] pth={pth_dst}")
        print(f"[voicer] index={index_dst}")
        return 0

    except Exception as exc:  # pylint: disable=broad-except
        print(f"[voicer] training failed: {exc}")
        if log_file:
            print(f"[voicer] full log: {log_file}")
        print(traceback.format_exc())
        return 1
    finally:
        if log_handle is not None:
            log_handle.close()


if __name__ == "__main__":
    raise SystemExit(main())
