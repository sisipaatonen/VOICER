#!/bin/sh
# Creates a stand-in engine for fast tests. It inverts the audio, and prints far
# more than a pipe can hold, because the real engine can be just as chatty.
#
#   make_fake_engine.sh <dir>
#
# The voice's file name selects the behaviour: "slow" and "broken" are special.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1/python/bin" "$1/bridge" "$1/rvc/rvc"
ln -sf "$(command -v python3)" "$1/python/bin/python3"
cp "$here/../engine/run_engine.sh" "$1/bridge/"
echo "fake" > "$1/VERSION"
cat > "$1/bridge/rvc_infer_bridge.py" <<'PY'
import os, sys, time, wave

args = dict(zip(sys.argv[1::2], sys.argv[2::2]))
voice = os.path.basename(args["--pth_path"])
print("x" * 1_000_000)
if "slow" in voice:
    time.sleep(60)
if "broken" in voice:
    print("[voicer] error: This .pth is not a finished RVC voice")
    sys.exit(1)

with wave.open(args["--input_wav"]) as source:
    params, frames = source.getparams(), source.readframes(source.getnframes())
assert params.sampwidth == 3 and params.nchannels == 1, params
out = bytearray()
for i in range(0, len(frames), 3):
    value = -int.from_bytes(frames[i : i + 3], "little", signed=True) // 2
    out += value.to_bytes(3, "little", signed=True)
with wave.open(args["--output_wav"], "w") as target:
    target.setparams(params)
    target.writeframes(bytes(out))
PY
