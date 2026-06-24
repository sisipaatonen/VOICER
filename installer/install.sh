#!/usr/bin/env bash
# =============================================================================
#  VOICER — macOS Installer
#  Usage:  ./installer/install.sh [options]
#
#  Options:
#    --build          Build the plugin from source before installing
#    --skip-python    Skip Python runtime / RVC dependency setup
#    --apps-dir DIR   Install Model Maker to DIR instead of /Applications
#    --help           Show this message
# =============================================================================
set -euo pipefail

# --------------------------------------------------------------------------- #
# Colours
# --------------------------------------------------------------------------- #
BOLD=$'\033[1m'
RESET=$'\033[0m'
BLUE=$'\033[0;34m'
GREEN=$'\033[0;32m'
YELLOW=$'\033[1;33m'
RED=$'\033[0;31m'
CYAN=$'\033[0;36m'

# --------------------------------------------------------------------------- #
# Paths
# --------------------------------------------------------------------------- #
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
BUILD_DIR="${PROJECT_ROOT}/build"

AU_SOURCE="${BUILD_DIR}/VoicerRVC_artefacts/Release/AU/Voicer RVC.component"
MODEL_MAKER_SOURCE="${BUILD_DIR}/VoicerModelMaker_artefacts/Release/Voicer Model Maker.app"

AU_DEST="${HOME}/Library/Audio/Plug-Ins/Components"
APPS_DIR="/Applications"

VOICER_DATA="${HOME}/Documents/VOICER"
TOOLS_DEST="${VOICER_DATA}/tools"
RVC_CLI_DEST="${VOICER_DATA}/.tmp/rvc-cli"

# --------------------------------------------------------------------------- #
# Parse arguments
# --------------------------------------------------------------------------- #
BUILD_FIRST=false
SKIP_PYTHON=false

while [[ $# -gt 0 ]]; do
    case "$1" in
        --build)        BUILD_FIRST=true;  shift ;;
        --skip-python)  SKIP_PYTHON=true;  shift ;;
        --apps-dir)     APPS_DIR="$2";     shift 2 ;;
        --help|-h)
            echo "Usage: $0 [--build] [--skip-python] [--apps-dir DIR]"
            exit 0
            ;;
        *)
            echo "${RED}Unknown option: $1${RESET}" >&2
            exit 1
            ;;
    esac
done

# --------------------------------------------------------------------------- #
# Helpers
# --------------------------------------------------------------------------- #
banner() {
    echo ""
    echo "${BOLD}${BLUE}━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━${RESET}"
    echo "${BOLD}  ◆◉ VOICER  —  Voice Transfer Plugin  ·  Installer${RESET}"
    echo "${BOLD}${BLUE}━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━${RESET}"
    echo ""
}

step()    { echo "${BOLD}${CYAN}▸${RESET} $*"; }
ok()      { echo "  ${GREEN}✓${RESET}  $*"; }
warn()    { echo "  ${YELLOW}⚠${RESET}  $*"; }
die()     { echo "  ${RED}✗${RESET}  $*" >&2; exit 1; }

require_macos() {
    if [[ "$(uname -s)" != "Darwin" ]]; then
        die "VOICER requires macOS. This installer does not support $(uname -s)."
    fi
}

require_xcode_cli() {
    if ! xcrun --show-sdk-path &>/dev/null; then
        die "Xcode Command-Line Tools not found.\n\n    Run: xcode-select --install\n"
    fi
}

# --------------------------------------------------------------------------- #
# Build
# --------------------------------------------------------------------------- #
do_build() {
    step "Building VOICER from source..."
    require_xcode_cli

    local sdk
    sdk="$(xcrun --show-sdk-path)"

    cmake -S "${PROJECT_ROOT}" -B "${BUILD_DIR}" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_CXX_FLAGS="-I${sdk}/usr/include/c++/v1" \
        -Wno-dev \
        > /dev/null \
        || die "CMake configuration failed."

    cmake --build "${BUILD_DIR}" --config Release \
        || die "Build failed — check errors above."

    ok "Build complete."
}

# --------------------------------------------------------------------------- #
# Install AU plugin
# --------------------------------------------------------------------------- #
install_au() {
    step "Installing Audio Unit plugin..."

    if [[ ! -d "${AU_SOURCE}" ]]; then
        echo ""
        echo "  ${RED}✗${RESET}  AU component not found at:"
        echo "      ${AU_SOURCE}"
        echo ""
        echo "  Build first:  ${BOLD}./installer/install.sh --build${RESET}"
        echo "  Or manually:"
        echo "      cmake -S . -B build -DCMAKE_BUILD_TYPE=Release"
        echo "      cmake --build build --config Release"
        echo ""
        exit 1
    fi

    mkdir -p "${AU_DEST}"
    rm -rf "${AU_DEST}/Voicer RVC.component"
    cp -R "${AU_SOURCE}" "${AU_DEST}/"
    ok "Audio Unit  →  ${AU_DEST}/Voicer RVC.component"
}

# --------------------------------------------------------------------------- #
# Install Model Maker app
# --------------------------------------------------------------------------- #
install_model_maker() {
    if [[ ! -d "${MODEL_MAKER_SOURCE}" ]]; then
        warn "Model Maker app not found — skipping."
        return
    fi

    step "Installing Voicer Model Maker..."
    mkdir -p "${APPS_DIR}"
    rm -rf "${APPS_DIR}/Voicer Model Maker.app"
    cp -R "${MODEL_MAKER_SOURCE}" "${APPS_DIR}/"
    ok "Model Maker  →  ${APPS_DIR}/Voicer Model Maker.app"
}

# --------------------------------------------------------------------------- #
# Install support files (tools + rvc-cli skeleton)
# --------------------------------------------------------------------------- #
install_data_files() {
    step "Installing support files..."

    mkdir -p "${VOICER_DATA}/models"
    mkdir -p "${TOOLS_DEST}"
    mkdir -p "${RVC_CLI_DEST}"

    # Bridge scripts used by the plugin at runtime
    local tool_scripts=(
        rvc_infer_bridge.py
        rvc_train_bridge.py
        rvc_profile_bridge.py
        ensure_python_runtime.sh
        run_model_maker.sh
    )

    for script in "${tool_scripts[@]}"; do
        local src="${PROJECT_ROOT}/tools/${script}"
        if [[ -f "${src}" ]]; then
            cp "${src}" "${TOOLS_DEST}/"
            chmod +x "${TOOLS_DEST}/${script}" 2>/dev/null || true
        else
            warn "${script} not found in tools/ — some features may be unavailable."
        fi
    done

    # requirements.txt for the Python runtime bootstrapper
    local req_src="${PROJECT_ROOT}/.tmp/rvc-cli/requirements.txt"
    if [[ -f "${req_src}" ]]; then
        cp "${req_src}" "${RVC_CLI_DEST}/"
        ok "Python requirements.txt copied."
    else
        warn "RVC requirements.txt not found — Python setup will be skipped."
    fi

    # Copy rvc-cli package so bridge scripts can import it at runtime
    local rvc_pkg_src="${PROJECT_ROOT}/.tmp/rvc-cli/rvc"
    if [[ -d "${rvc_pkg_src}" ]]; then
        rm -rf "${RVC_CLI_DEST}/rvc"
        cp -R "${rvc_pkg_src}" "${RVC_CLI_DEST}/"
        ok "rvc-cli package copied."
    fi

    ok "Support files  →  ${VOICER_DATA}/"
}

# --------------------------------------------------------------------------- #
# Python runtime
# --------------------------------------------------------------------------- #
setup_python() {
    if [[ "${SKIP_PYTHON}" == "true" ]]; then
        warn "Python setup skipped (--skip-python)."
        return
    fi

    local bootstrap="${TOOLS_DEST}/ensure_python_runtime.sh"
    if [[ ! -f "${bootstrap}" ]]; then
        warn "ensure_python_runtime.sh not found — Python setup skipped."
        return
    fi

    step "Setting up Python runtime for RVC inference..."
    echo "  (This downloads Miniforge and RVC dependencies on first run."
    echo "   May take several minutes — please be patient.)"
    echo ""

    if bash "${bootstrap}" --project_root "${VOICER_DATA}" 2>&1 \
            | grep -E '^\[voicer\]' \
            | sed 's/^/  /'; then
        ok "Python runtime ready."
    else
        warn "Python setup reported warnings. RVC (.pth) models may require manual setup."
        warn "Re-run at any time:  bash ~/Documents/VOICER/tools/ensure_python_runtime.sh"
    fi
}

# --------------------------------------------------------------------------- #
# Register the Audio Unit with auval
# --------------------------------------------------------------------------- #
register_au() {
    step "Registering Audio Unit with system..."
    # killall kills the AU cache daemon so macOS rescans on next DAW launch
    if killall -9 AudioComponentRegistrar 2>/dev/null; then
        ok "AU cache cleared — DAW will rescan on next launch."
    else
        # Not running — that's fine
        ok "Ready for DAW rescan."
    fi
}

# --------------------------------------------------------------------------- #
# Main
# --------------------------------------------------------------------------- #
require_macos
banner

echo "  Installing from:  ${PROJECT_ROOT}"
echo "  Data directory:   ${VOICER_DATA}"
echo ""

[[ "${BUILD_FIRST}" == "true" ]] && do_build

install_au
install_model_maker
install_data_files
setup_python
register_au

# --------------------------------------------------------------------------- #
# Done
# --------------------------------------------------------------------------- #
echo ""
echo "${BOLD}${GREEN}━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━${RESET}"
echo "${BOLD}  VOICER installed successfully!${RESET}"
echo "${BOLD}${GREEN}━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━${RESET}"
echo ""
echo "  ${BOLD}Next steps:${RESET}"
echo "  1. Restart Logic Pro (or your DAW)"
echo "  2. Add 'Voicer RVC' as an Audio FX on any audio track"
echo "  3. Open ${BOLD}Voicer Model Maker${RESET} from /Applications to train a voice model"
echo "  4. Load the model in the plugin and click ${BOLD}Start Transfer${RESET}"
echo ""
echo "  Plugin AU path:    ${AU_DEST}/Voicer RVC.component"
echo "  Model Maker:       ${APPS_DIR}/Voicer Model Maker.app"
echo "  Models & data:     ${VOICER_DATA}/"
echo ""
