#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build"

if [[ ! -d "${BUILD_DIR}" ]]; then
  echo "Build directory not found: ${BUILD_DIR}"
  echo "Run CMake configure first."
  exit 1
fi

SDK="$(xcrun --show-sdk-path)"
echo "Building Voicer AU..."
CPLUS_INCLUDE_PATH="${SDK}/usr/include/c++/v1" cmake --build "${BUILD_DIR}" --config Release

echo "Refreshing AudioComponentRegistrar..."
killall -9 AudioComponentRegistrar 2>/dev/null || true
sleep 1

echo "Running AU validation..."
auval -v aufx VCRV VOCR

echo "AU test rig finished."
