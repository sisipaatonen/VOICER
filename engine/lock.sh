#!/usr/bin/env bash
# Regenerate the pinned dependency lists for both Mac architectures.
# Runs on any OS; needs uv (https://docs.astral.sh/uv/).
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"

lock() {
  local arch="$1" platform="$2"
  uv pip compile requirements.in "torch-${arch}.in" \
    --python-version 3.11 \
    --python-platform "${platform}" \
    --generate-hashes \
    --no-header \
    --quiet \
    --output-file "requirements-${arch}.lock"
}

lock arm64  aarch64-apple-darwin
lock x86_64 x86_64-apple-darwin
