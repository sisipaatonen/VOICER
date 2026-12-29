#!/usr/bin/env python3
"""Convert a spoken sentence with the built engine and measure the result.

Usage: self_test.py <engine dir> <speech.wav> <voice.pth> <work dir>
Run it with the engine's own Python.
"""

import os
import subprocess
import sys

import numpy as np
import soundfile as sf


def median_pitch(path: str) -> float:
    import librosa

    audio, rate = librosa.load(path, sr=16000)
    f0, voiced, _ = librosa.pyin(audio, fmin=60, fmax=800, sr=rate)
    return float(np.nanmedian(f0[voiced]))


def run(engine: str, speech: str, voice: str, work: str, name: str, *extra: str) -> str:
    out = os.path.join(work, f"{name}.wav")
    log = os.path.join(work, f"{name}.log")
    code = subprocess.run(
        [
            "/bin/sh",
            os.path.join(engine, "bridge", "run_engine.sh"),
            log,
            "rvc_infer_bridge.py",
            "--input_wav", speech,
            "--output_wav", out,
            "--pth_path", voice,
            *extra,
        ],
        check=False,
    ).returncode
    if code != 0 or not os.path.isfile(out):
        with open(log, encoding="utf-8", errors="ignore") as handle:
            print(handle.read())
        raise SystemExit(f"FAIL {name}: exit code {code}")

    source, result = sf.info(speech), sf.info(out)
    assert result.samplerate == source.samplerate, (result.samplerate, source.samplerate)
    assert result.frames == source.frames, (result.frames, source.frames)
    rms = float(np.sqrt(np.mean(sf.read(out)[0] ** 2)))
    assert rms > 0.005, f"{name} is almost silent (rms {rms})"
    return out


def main() -> None:
    engine, speech, voice, work = (os.path.abspath(a) for a in sys.argv[1:5])
    os.makedirs(work, exist_ok=True)

    plain = median_pitch(run(engine, speech, voice, work, "plain"))
    up = median_pitch(run(engine, speech, voice, work, "octave_up", "--pitch", "12"))
    ratio = up / plain
    print(f"pitch: plain {plain:.0f} Hz, +12 {up:.0f} Hz, ratio {ratio:.2f}")
    assert 1.8 < ratio < 2.2, "pitch control does not work"

    run(engine, speech, voice, work, "formant",
        "--formant_shifting", "true", "--formant_qfrency", "1.1", "--formant_timbre", "1.1")
    print("engine self-test passed")


if __name__ == "__main__":
    main()
