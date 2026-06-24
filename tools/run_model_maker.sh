#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP_PATH="${ROOT_DIR}/build/VoicerModelMaker_artefacts/Release/Voicer Model Maker.app"

if [[ ! -d "${APP_PATH}" ]]; then
  echo "Model Maker app not found."
  echo "Build first: ./tools/au_test_rig.sh"
  exit 1
fi

# Ensure an old in-memory app instance is not reused after rebuild.
pkill -x "Voicer Model Maker" >/dev/null 2>&1 || true
open -n "${APP_PATH}"
