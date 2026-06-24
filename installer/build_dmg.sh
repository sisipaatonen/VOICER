#!/usr/bin/env bash
# =============================================================================
#  VOICER — build_dmg.sh
#  Creates a native macOS installer:
#    VOICER-<version>.pkg   (double-clickable, standard macOS wizard)
#    VOICER-<version>.dmg   (DMG wrapping the .pkg for distribution)
#
#  Usage:
#    ./installer/build_dmg.sh [--version 1.0.0-beta1] [--out DIR]
#
#  Requires (all ship with macOS):
#    pkgbuild, productbuild, hdiutil, osascript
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

step()  { echo "${BOLD}${CYAN}▸${RESET} $*"; }
ok()    { echo "  ${GREEN}✓${RESET}  $*"; }
warn()  { echo "  ${YELLOW}⚠${RESET}  $*"; }
die()   { echo "  ${RED}✗${RESET}  $*" >&2; exit 1; }

# --------------------------------------------------------------------------- #
# Paths
# --------------------------------------------------------------------------- #
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
BUILD_DIR="${PROJECT_ROOT}/build"

AU_SOURCE="${BUILD_DIR}/VoicerRVC_artefacts/Release/AU/Voicer RVC.component"
MODEL_MAKER_SOURCE="${BUILD_DIR}/VoicerModelMaker_artefacts/Release/Voicer Model Maker.app"

VERSION="1.0.0-beta1"
OUT_DIR="${PROJECT_ROOT}/dist"

# --------------------------------------------------------------------------- #
# Parse arguments
# --------------------------------------------------------------------------- #
while [[ $# -gt 0 ]]; do
    case "$1" in
        --version)  VERSION="$2";  shift 2 ;;
        --out)      OUT_DIR="$2";  shift 2 ;;
        --help|-h)
            echo "Usage: $0 [--version VERSION] [--out DIR]"
            exit 0
            ;;
        *)
            echo "${RED}Unknown option: $1${RESET}" >&2
            exit 1
            ;;
    esac
done

PKG_NAME="VOICER-${VERSION}.pkg"
DMG_NAME="VOICER-${VERSION}.dmg"
STAGING="${OUT_DIR}/.staging"

# --------------------------------------------------------------------------- #
# Pre-flight checks
# --------------------------------------------------------------------------- #
echo ""
echo "${BOLD}${BLUE}━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━${RESET}"
echo "${BOLD}  ◆◉ VOICER  —  DMG / PKG Builder  (v${VERSION})${RESET}"
echo "${BOLD}${BLUE}━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━${RESET}"
echo ""

for tool in pkgbuild productbuild hdiutil; do
    command -v "$tool" &>/dev/null || die "Required tool '$tool' not found. Install Xcode Command-Line Tools."
done

[[ -d "${AU_SOURCE}" ]]          || die "AU plugin not found: ${AU_SOURCE}\n  Build first with: cmake --build build --config Release"
[[ -d "${MODEL_MAKER_SOURCE}" ]] || die "Model Maker app not found: ${MODEL_MAKER_SOURCE}"

step "Build output verified."

# --------------------------------------------------------------------------- #
# Staging area
# --------------------------------------------------------------------------- #
step "Setting up staging area..."
rm -rf "${STAGING}"
mkdir -p "${STAGING}"

# Payload roots (paths are relative to install root /)
PAYLOAD_PLUGIN="${STAGING}/payload_plugin"
PAYLOAD_APP="${STAGING}/payload_app"
PAYLOAD_SUPPORT="${STAGING}/payload_support"

mkdir -p "${PAYLOAD_PLUGIN}/Library/Audio/Plug-Ins/Components"
mkdir -p "${PAYLOAD_APP}/Applications"
mkdir -p "${PAYLOAD_SUPPORT}/Library/Application Support/VOICER/tools"
mkdir -p "${PAYLOAD_SUPPORT}/Library/Application Support/VOICER/rvc-cli"

# Copy AU plugin  →  /Library/Audio/Plug-Ins/Components/
cp -R "${AU_SOURCE}" \
      "${PAYLOAD_PLUGIN}/Library/Audio/Plug-Ins/Components/"

# Copy Model Maker  →  /Applications/
cp -R "${MODEL_MAKER_SOURCE}" \
      "${PAYLOAD_APP}/Applications/"

# Copy tools scripts  →  /Library/Application Support/VOICER/tools/
TOOLS_SCRIPTS=(
    rvc_infer_bridge.py
    rvc_train_bridge.py
    rvc_profile_bridge.py
    ensure_python_runtime.sh
    run_model_maker.sh
)
for script in "${TOOLS_SCRIPTS[@]}"; do
    src="${PROJECT_ROOT}/tools/${script}"
    if [[ -f "${src}" ]]; then
        cp "${src}" "${PAYLOAD_SUPPORT}/Library/Application Support/VOICER/tools/"
    else
        warn "tools/${script} not found — some features may be limited."
    fi
done

# Copy rvc-cli requirements + rvc package  →  /Library/Application Support/VOICER/rvc-cli/
REQ_SRC="${PROJECT_ROOT}/.tmp/rvc-cli/requirements.txt"
if [[ -f "${REQ_SRC}" ]]; then
    cp "${REQ_SRC}" "${PAYLOAD_SUPPORT}/Library/Application Support/VOICER/rvc-cli/"
fi
RVC_PKG_SRC="${PROJECT_ROOT}/.tmp/rvc-cli/rvc"
if [[ -d "${RVC_PKG_SRC}" ]]; then
    cp -R "${RVC_PKG_SRC}" "${PAYLOAD_SUPPORT}/Library/Application Support/VOICER/rvc-cli/"
fi

ok "Staging complete."

# --------------------------------------------------------------------------- #
# Build component .pkg files
# --------------------------------------------------------------------------- #
step "Building component packages..."
PKGS_DIR="${STAGING}/pkgs"
mkdir -p "${PKGS_DIR}"

pkgbuild \
    --root "${PAYLOAD_PLUGIN}" \
    --identifier "com.voicer.plugin" \
    --version "${VERSION}" \
    --install-location "/" \
    "${PKGS_DIR}/plugin.pkg" \
    > /dev/null

ok "plugin.pkg (Audio Unit  →  /Library/Audio/Plug-Ins/Components/)"

pkgbuild \
    --root "${PAYLOAD_APP}" \
    --identifier "com.voicer.modelmaker" \
    --version "${VERSION}" \
    --install-location "/" \
    "${PKGS_DIR}/modelmaker.pkg" \
    > /dev/null

ok "modelmaker.pkg (Model Maker  →  /Applications/)"

pkgbuild \
    --root "${PAYLOAD_SUPPORT}" \
    --identifier "com.voicer.support" \
    --version "${VERSION}" \
    --install-location "/" \
    --scripts "${SCRIPT_DIR}/pkg_scripts" \
    "${PKGS_DIR}/support.pkg" \
    > /dev/null

ok "support.pkg (tools + scripts with postinstall)"

# --------------------------------------------------------------------------- #
# distribution.xml
# --------------------------------------------------------------------------- #
step "Writing distribution.xml..."
cat > "${STAGING}/distribution.xml" << DISTXML
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
    <title>VOICER — Voice Transfer</title>
    <organization>com.voicer</organization>
    <domains enable_localSystem="true"/>
    <options require-scripts="false"
             customize="never"
             rootVolumeOnly="true"
             allow-external-scripts="false"/>

    <welcome    file="welcome.html"    mime-type="text/html"/>
    <readme     file="readme.html"     mime-type="text/html"/>
    <conclusion file="conclusion.html" mime-type="text/html"/>

    <choices-outline>
        <line choice="plugin"/>
        <line choice="modelmaker"/>
        <line choice="support"/>
    </choices-outline>

    <choice id="plugin"
            title="Voicer RVC — Audio Unit Plugin"
            description="Installs the Voicer RVC Audio Unit into /Library/Audio/Plug-Ins/Components/ so it appears in Logic Pro, GarageBand, and other AU hosts."
            start_selected="true"
            start_enabled="true"
            start_visible="true">
        <pkg-ref id="com.voicer.plugin"/>
    </choice>

    <choice id="modelmaker"
            title="Voicer Model Maker"
            description="Installs the Voicer Model Maker application into /Applications/ for training your own voice models."
            start_selected="true"
            start_enabled="true"
            start_visible="true">
        <pkg-ref id="com.voicer.modelmaker"/>
    </choice>

    <choice id="support"
            title="Support Files"
            description="Deploys Python bridge scripts and RVC inference libraries to ~/Documents/VOICER/tools/ — required for .pth RVC model inference and training."
            start_selected="true"
            start_enabled="true"
            start_visible="true">
        <pkg-ref id="com.voicer.support"/>
    </choice>

    <pkg-ref id="com.voicer.plugin"
             version="${VERSION}"
             onConclusion="none">plugin.pkg</pkg-ref>
    <pkg-ref id="com.voicer.modelmaker"
             version="${VERSION}"
             onConclusion="none">modelmaker.pkg</pkg-ref>
    <pkg-ref id="com.voicer.support"
             version="${VERSION}"
             onConclusion="none">support.pkg</pkg-ref>
</installer-gui-script>
DISTXML

# --------------------------------------------------------------------------- #
# HTML content for the installer wizard
# --------------------------------------------------------------------------- #
cat > "${STAGING}/welcome.html" << 'HTML'
<!DOCTYPE html>
<html>
<head><meta charset="utf-8"/>
<style>
  body { font-family: -apple-system, sans-serif; font-size: 13px; color: #1a1a2e; margin: 20px; }
  h2   { color: #7B5CF0; margin-bottom: 4px; }
  p    { line-height: 1.5; }
  ul   { padding-left: 20px; }
  li   { margin-bottom: 4px; }
</style>
</head>
<body>
<h2>◆◉ VOICER — Voice Transfer</h2>
<p>Welcome! This installer will set up:</p>
<ul>
  <li><strong>Voicer RVC</strong> — Audio Unit plugin for Logic Pro and other AU hosts</li>
  <li><strong>Voicer Model Maker</strong> — standalone app for training your own voice models</li>
  <li><strong>Support files</strong> — Python bridge scripts for RVC inference</li>
</ul>
<p>The installer requires your administrator password to copy files into
<code>/Library/Audio/Plug-Ins/Components/</code> and <code>/Applications/</code>.</p>
<p>After installation, restart your DAW and scan for Audio Units.
VOICER local models (<code>.voicer.json</code>) work immediately —
RVC neural models (<code>.pth</code>) require a one-time Python runtime download
the first time you use Voicer Model Maker (internet required for that step only).</p>
</body>
</html>
HTML

cat > "${STAGING}/readme.html" << 'HTML'
<!DOCTYPE html>
<html>
<head><meta charset="utf-8"/>
<style>
  body { font-family: -apple-system, sans-serif; font-size: 13px; color: #1a1a2e; margin: 20px; }
  h2   { color: #7B5CF0; }
  h3   { color: #22D3A0; margin-bottom: 4px; margin-top: 16px; }
  code { background: #f0f0f8; padding: 1px 4px; border-radius: 3px; font-size: 12px; }
  p, li { line-height: 1.5; }
</style>
</head>
<body>
<h2>Quick Start</h2>

<h3>1 — Create a voice model</h3>
<p>Open <strong>Voicer Model Maker</strong> from your Applications folder.
Select a folder of voice recordings (WAV, AIFF, FLAC, MP3, M4A) and
click <strong>Train Model</strong>.</p>

<h3>2 — Load the plugin in your DAW</h3>
<p>Insert <strong>Voicer RVC</strong> as an Audio FX on an audio track in Logic Pro.
Click <strong>Load Model</strong> and choose the <code>.voicer.json</code> file you just trained.</p>

<h3>3 — Capture and convert</h3>
<p>Click <strong>Start Transfer</strong>, then play your audio in Logic Pro.
Stop playback to render. Play back again to hear the converted voice.</p>

<h3>Internet requirement</h3>
<p>The plugin and local models work <em>entirely offline</em>.
RVC neural models (<code>.pth</code>) require a one-time Python download
the first time you open Model Maker — after that, everything runs locally.</p>

<h3>Model folder</h3>
<p>All models and support files are stored in:<br/>
<code>~/Documents/VOICER/</code></p>
</body>
</html>
HTML

cat > "${STAGING}/conclusion.html" << 'HTML'
<!DOCTYPE html>
<html>
<head><meta charset="utf-8"/>
<style>
  body { font-family: -apple-system, sans-serif; font-size: 13px; color: #1a1a2e; margin: 20px; }
  h2   { color: #22D3A0; }
  p    { line-height: 1.5; }
  ol   { padding-left: 20px; }
  li   { margin-bottom: 6px; }
  code { background: #f0f0f8; padding: 1px 4px; border-radius: 3px; font-size: 12px; }
</style>
</head>
<body>
<h2>VOICER installed successfully!</h2>
<ol>
  <li>Quit and relaunch Logic Pro (or your DAW).</li>
  <li>Add <strong>Voicer RVC</strong> as an Audio FX plugin on an audio track.</li>
  <li>Open <strong>Voicer Model Maker</strong> from Applications to train your first voice model.</li>
  <li>Load the model in the plugin and click <strong>Start Transfer</strong>.</li>
</ol>
<p>Models are stored in <code>~/Documents/VOICER/models/</code>.</p>
</body>
</html>
HTML

ok "Installer wizard content written."

# --------------------------------------------------------------------------- #
# Build product archive (.pkg)
# --------------------------------------------------------------------------- #
step "Building product archive (${PKG_NAME})..."
mkdir -p "${OUT_DIR}"

productbuild \
    --distribution "${STAGING}/distribution.xml" \
    --package-path "${PKGS_DIR}" \
    --resources "${STAGING}" \
    "${OUT_DIR}/${PKG_NAME}" \
    > /dev/null

ok "Package: ${OUT_DIR}/${PKG_NAME}"

# --------------------------------------------------------------------------- #
# Build DMG
# --------------------------------------------------------------------------- #
step "Building DMG (${DMG_NAME})..."

# Staging folder that goes into the DMG
DMG_CONTENT="${STAGING}/dmg_content"
rm -rf "${DMG_CONTENT}"
mkdir -p "${DMG_CONTENT}"

# Put the .pkg inside
cp "${OUT_DIR}/${PKG_NAME}" "${DMG_CONTENT}/"

# A simple README file at the root of the DMG
cat > "${DMG_CONTENT}/Install VOICER.txt" << README
VOICER — Voice Transfer Plugin
================================

Double-click "${PKG_NAME}" to install.

The installer will guide you through setup and requires
your Mac administrator password.

After installation:
  1. Restart Logic Pro (or your DAW)
  2. Add "Voicer RVC" as an Audio FX on any audio track
  3. Open "Voicer Model Maker" from /Applications
     to train your first voice model

Requirements:
  • macOS 12 or later
  • Apple Silicon or Intel Mac
  • Logic Pro, GarageBand, or any AU-compatible DAW
  • Internet required only for the one-time Python
    runtime download (RVC neural models only)

Support: ~/Documents/VOICER/
README

# Create compressed read-only DMG directly from the content folder.
# hdiutil auto-sizes from srcfolder — no manual size limit needed.
hdiutil create \
    -volname "VOICER ${VERSION}" \
    -srcfolder "${DMG_CONTENT}" \
    -ov \
    -format UDZO \
    -imagekey zlib-level=9 \
    "${OUT_DIR}/${DMG_NAME}" \
    > /dev/null
ok "DMG: ${OUT_DIR}/${DMG_NAME}"

# --------------------------------------------------------------------------- #
# Cleanup staging
# --------------------------------------------------------------------------- #
rm -rf "${STAGING}"

# --------------------------------------------------------------------------- #
# Summary
# --------------------------------------------------------------------------- #
echo ""
echo "${BOLD}${GREEN}━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━${RESET}"
echo "${BOLD}  Done!${RESET}"
echo "${BOLD}${GREEN}━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━${RESET}"
echo ""
echo "  ${BOLD}Distributable files in ${OUT_DIR}/${RESET}"
echo ""
echo "  PKG  ${OUT_DIR}/${PKG_NAME}"
ls -lh "${OUT_DIR}/${PKG_NAME}" | awk '{printf "       %s\n", $5}'
echo ""
echo "  DMG  ${OUT_DIR}/${DMG_NAME}"
ls -lh "${OUT_DIR}/${DMG_NAME}" | awk '{printf "       %s\n", $5}'
echo ""
echo "  Send beta users the .dmg — they double-click to mount, then"
echo "  double-click the .pkg installer inside. No command line needed."
echo ""
