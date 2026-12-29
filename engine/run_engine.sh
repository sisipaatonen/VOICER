#!/bin/sh
# Starts a VOICER engine script with the bundled Python.
#
#   run_engine.sh <log file> <script.py> [args...]
#
# All output goes to the log file. The plugin must never have to drain a pipe:
# an unread pipe fills up and blocks the engine forever.
#
# The DAW's environment is not trusted. A PYTHONPATH or a user site-packages
# folder from another Python install would otherwise shadow the bundled packages.
engine_dir=$(cd "$(dirname "$0")/.." && pwd) || exit 127
log="$1"
shift
mkdir -p "$(dirname "$log")"

unset PYTHONHOME PYTHONPATH PYTHONSTARTUP VIRTUAL_ENV CONDA_PREFIX
unset DYLD_LIBRARY_PATH DYLD_INSERT_LIBRARIES DYLD_FRAMEWORK_PATH
export PYTHONNOUSERSITE=1
export PYTHONDONTWRITEBYTECODE=1
export PYTHONUNBUFFERED=1
export PYTHONUTF8=1
export TRANSFORMERS_OFFLINE=1
export HF_HUB_OFFLINE=1
export KMP_DUPLICATE_LIB_OK=TRUE
export PYTORCH_ENABLE_MPS_FALLBACK=1

# The engine is installed read-only, so every cache goes to the user's folder.
cache="${VOICER_CACHE:-$HOME/Library/Caches/VOICER}"
mkdir -p "$cache/numba" "$cache/matplotlib"
export NUMBA_CACHE_DIR="$cache/numba"
export MPLCONFIGDIR="$cache/matplotlib"
export MPLBACKEND=Agg

script="$1"
shift
exec "$engine_dir/python/bin/python3" "$engine_dir/bridge/$script" "$@" >"$log" 2>&1
