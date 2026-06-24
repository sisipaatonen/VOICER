#!/usr/bin/env bash
# =============================================================================
#  VOICER — build_update.sh
#  Creates a lightweight update .pkg + .dmg that patches an existing install.
#  Only ships updated scripts and the postinstall fix — no large rvc-cli payload.
#
#  Usage:
#    ./installer/build_update.sh [--version 1.0.5-beta6] [--out DIR]
# =============================================================================
set -euo pipefail

BOLD=$'\033[1m'
RESET=$'\033[0m'
BLUE=$'\033[0;34m'
GREEN=$'\033[0;32m'
RED=$'\033[0;31m'
CYAN=$'\033[0;36m'

step()  { echo "${BOLD}${CYAN}▸${RESET} $*"; }
ok()    { echo "  ${GREEN}✓${RESET}  $*"; }
die()   { echo "  ${RED}✗${RESET}  $*" >&2; exit 1; }

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
BUILD_DIR="${PROJECT_ROOT}/build"

AU_SOURCE="${BUILD_DIR}/VoicerRVC_artefacts/Release/AU/Voicer RVC.component"
VERSION="1.0.5-update1"
OUT_DIR="${PROJECT_ROOT}/dist"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --version)  VERSION="$2";  shift 2 ;;
        --out)      OUT_DIR="$2";  shift 2 ;;
        *)          die "Unknown option: $1" ;;
    esac
done

PKG_NAME="VOICER-${VERSION}.pkg"
DMG_NAME="VOICER-${VERSION}.dmg"
STAGING="${OUT_DIR}/.staging_update"

echo ""
echo "${BOLD}${BLUE}━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━${RESET}"
echo "${BOLD}  ◆◉ VOICER  —  Update Builder  (v${VERSION})${RESET}"
echo "${BOLD}${BLUE}━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━${RESET}"
echo ""

[[ -d "${AU_SOURCE}" ]] || die "AU plugin not found. Build first."

# ---- Staging ----
step "Setting up lightweight staging area..."
rm -rf "${STAGING}"
mkdir -p "${STAGING}"

# Plugin (small — just the .component binary, ~5MB)
PAYLOAD_PLUGIN="${STAGING}/payload_plugin"
mkdir -p "${PAYLOAD_PLUGIN}/Library/Audio/Plug-Ins/Components"
cp -R "${AU_SOURCE}" "${PAYLOAD_PLUGIN}/Library/Audio/Plug-Ins/Components/"

# Updated tools scripts only (tiny — a few KB)
PAYLOAD_SUPPORT="${STAGING}/payload_support"
mkdir -p "${PAYLOAD_SUPPORT}/Library/Application Support/VOICER/tools"
TOOLS_SCRIPTS=(
    rvc_infer_bridge.py
    rvc_train_bridge.py
    rvc_profile_bridge.py
    ensure_python_runtime.sh
)
for script in "${TOOLS_SCRIPTS[@]}"; do
    src="${PROJECT_ROOT}/tools/${script}"
    [[ -f "${src}" ]] && cp "${src}" "${PAYLOAD_SUPPORT}/Library/Application Support/VOICER/tools/"
done

ok "Staging complete (plugin + scripts only, no rvc-cli)."

# ---- Build component packages ----
step "Building update packages..."
PKGS_DIR="${STAGING}/pkgs"
mkdir -p "${PKGS_DIR}" "${OUT_DIR}"

pkgbuild \
    --root "${PAYLOAD_PLUGIN}" \
    --identifier "com.voicer.plugin" \
    --version "${VERSION}" \
    --install-location "/" \
    "${PKGS_DIR}/plugin.pkg" > /dev/null

ok "plugin.pkg (updated AU binary)"

pkgbuild \
    --root "${PAYLOAD_SUPPORT}" \
    --identifier "com.voicer.support.update" \
    --version "${VERSION}" \
    --install-location "/" \
    --scripts "${SCRIPT_DIR}/pkg_scripts" \
    "${PKGS_DIR}/support_update.pkg" > /dev/null

ok "support_update.pkg (updated scripts + quarantine fix)"

# ---- distribution.xml ----
step "Writing distribution.xml..."
DIST_XML="${STAGING}/distribution.xml"
cat > "${DIST_XML}" <<'DISTEOF'
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
    <title>VOICER Update</title>
    <options customize="never" require-scripts="false"/>
    <choices-outline>
        <line choice="plugin"/>
        <line choice="support_update"/>
    </choices-outline>
    <choice id="plugin" title="Voicer RVC Plugin (update)">
        <pkg-ref id="com.voicer.plugin"/>
    </choice>
    <choice id="support_update" title="Updated Scripts &amp; Fixes">
        <pkg-ref id="com.voicer.support.update"/>
    </choice>
    <pkg-ref id="com.voicer.plugin">plugin.pkg</pkg-ref>
    <pkg-ref id="com.voicer.support.update">support_update.pkg</pkg-ref>
</installer-gui-script>
DISTEOF

ok "Distribution written."

# ---- Product archive ----
step "Building product archive (${PKG_NAME})..."
productbuild \
    --distribution "${DIST_XML}" \
    --package-path "${PKGS_DIR}" \
    "${OUT_DIR}/${PKG_NAME}" > /dev/null

ok "Package: ${OUT_DIR}/${PKG_NAME}"

# ---- DMG ----
step "Building DMG (${DMG_NAME})..."
DMG_CONTENT="${STAGING}/dmg_content"
mkdir -p "${DMG_CONTENT}"
cp "${OUT_DIR}/${PKG_NAME}" "${DMG_CONTENT}/"

hdiutil create \
    -srcfolder "${DMG_CONTENT}" \
    -volname "VOICER Update ${VERSION}" \
    -format UDZO \
    -imagekey zlib-level=9 \
    "${OUT_DIR}/${DMG_NAME}" > /dev/null

ok "DMG: ${OUT_DIR}/${DMG_NAME}"

# ---- Cleanup ----
rm -rf "${STAGING}"

echo ""
echo "${BOLD}${GREEN}━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━${RESET}"
echo "${BOLD}  Done!${RESET}"
echo "${BOLD}${GREEN}━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━${RESET}"
echo ""
echo "  ${BOLD}Update files in ${OUT_DIR}/${RESET}"
echo ""
PKG_SIZE=$(du -h "${OUT_DIR}/${PKG_NAME}" | awk '{print $1}')
DMG_SIZE=$(du -h "${OUT_DIR}/${DMG_NAME}" | awk '{print $1}')
echo "  PKG  ${OUT_DIR}/${PKG_NAME}"
echo "       ${PKG_SIZE}"
echo ""
echo "  DMG  ${OUT_DIR}/${DMG_NAME}"
echo "       ${DMG_SIZE}"
echo ""
echo "  Send beta users the .dmg — installs over existing VOICER."
