#!/usr/bin/env bash
# Build the VOICER installer for one Mac architecture.
#
#   installer/build_pkg.sh --engine DIR --build DIR --voices DIR --out DIR
#
#   --engine  output of engine/build_engine.sh
#   --build   CMake build folder with the plugin and Model Maker
#   --voices  folder with the .pth voices to include
#
# To sign and notarize, set DEVELOPER_ID_APPLICATION and DEVELOPER_ID_INSTALLER
# to the certificate names, and NOTARY_KEY (a .p8 file), NOTARY_KEY_ID and
# NOTARY_ISSUER. Without them the installer works, but macOS asks people to
# approve it in System Settings.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "${HERE}/.." && pwd)"
ENGINE="" BUILD="" VOICES="" OUT=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --engine) ENGINE="$2" ;;
    --build)  BUILD="$2" ;;
    --voices) VOICES="$2" ;;
    --out)    OUT="$2" ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
  shift 2
done
[[ -n "${ENGINE}" && -n "${BUILD}" && -n "${VOICES}" && -n "${OUT}" ]] || { sed -n '2,9p' "$0"; exit 2; }

VERSION="$(head -1 "${ROOT}/VERSION")"
ARCH="$(tail -1 "${ENGINE}/VERSION")"
APP_ID="${DEVELOPER_ID_APPLICATION:-}"
INSTALLER_ID="${DEVELOPER_ID_INSTALLER:-}"

WORK="$(mktemp -d)"
trap 'rm -rf "${WORK}"' EXIT
APPS="${WORK}/apps" SUPPORT="${WORK}/support" PKGS="${WORK}/pkgs"
mkdir -p "${APPS}/Library/Audio/Plug-Ins/Components" "${APPS}/Applications" \
         "${SUPPORT}/voices" "${PKGS}" "${OUT}"

echo "==> Collect files"
ditto "${BUILD}/VoicerRVC_artefacts/Release/AU/Voicer RVC.component" \
      "${APPS}/Library/Audio/Plug-Ins/Components/Voicer RVC.component"
ditto "${BUILD}/VoicerModelMaker_artefacts/Release/Voicer Model Maker.app" \
      "${APPS}/Applications/Voicer Model Maker.app"
ditto "${ENGINE}" "${SUPPORT}/engine"
cp "${ROOT}/THIRD_PARTY.md" "${SUPPORT}/"
find "${VOICES}" -maxdepth 1 -name "*.pth" -exec cp {} "${SUPPORT}/voices/" \;
echo "Voices: $(cd "${SUPPORT}/voices" && ls)"

echo "==> Sign"
sign() {
  if [[ -n "${APP_ID}" ]]; then
    codesign --force --timestamp --options runtime --sign "${APP_ID}" "$@"
  else
    codesign --force --sign - "$@"
  fi
}
if [[ -n "${APP_ID}" ]]; then
  # Every library in the engine needs our signature before Apple notarizes it.
  while IFS= read -r -d '' file; do
    if file -b "${file}" | grep -q "Mach-O"; then
      sign --entitlements "${HERE}/engine.entitlements" "${file}"
    fi
  done < <(find "${SUPPORT}/engine" -type f \( -perm -u+x -o -name "*.so" -o -name "*.dylib" \) -print0)
fi
sign "${APPS}/Library/Audio/Plug-Ins/Components/Voicer RVC.component"
sign "${APPS}/Applications/Voicer Model Maker.app"

echo "==> Build packages"
# By default Installer searches the disk for an existing copy of an app and
# updates that one instead, for example in someone's build folder.
pkgbuild --analyze --root "${APPS}" "${WORK}/components.plist" >/dev/null
# Only apps have this setting; Audio Units do not.
i=0 changed=0
while /usr/libexec/PlistBuddy -c "Print :${i}" "${WORK}/components.plist" >/dev/null 2>&1; do
  if /usr/libexec/PlistBuddy -c "Print :${i}:BundleIsRelocatable" "${WORK}/components.plist" >/dev/null 2>&1; then
    /usr/libexec/PlistBuddy -c "Set :${i}:BundleIsRelocatable false" "${WORK}/components.plist"
    changed=$((changed + 1))
  fi
  i=$((i + 1))
done
[[ "${i}" -eq 2 && "${changed}" -ge 1 ]] || { echo "Unexpected component list:" >&2; cat "${WORK}/components.plist" >&2; exit 1; }

pkgbuild --quiet --root "${APPS}" --component-plist "${WORK}/components.plist" \
  --identifier com.voicer.apps --version "${VERSION}" --install-location / "${PKGS}/apps.pkg"
pkgbuild --quiet --root "${SUPPORT}" --scripts "${HERE}/scripts" \
  --compression latest --min-os-version 12.0 \
  --identifier com.voicer.engine --version "${VERSION}" \
  --install-location "/Library/Application Support/VOICER" "${PKGS}/engine.pkg"

if [[ "${ARCH}" == "arm64" ]]; then
  WANTS_ARM=true  OTHER="the Intel installer"
else
  WANTS_ARM=false OTHER="the Apple Silicon installer"
fi
sed -e "s/@VERSION@/${VERSION}/g" -e "s/@ARCH@/${ARCH}/g" \
    -e "s/@WANTS_ARM@/${WANTS_ARM}/g" -e "s/@OTHER@/${OTHER}/g" \
    "${HERE}/distribution.xml" > "${WORK}/distribution.xml"

case "${ARCH}" in arm64) LABEL="Apple-Silicon" ;; *) LABEL="Intel" ;; esac
RESULT="${OUT}/VOICER-${VERSION}-${LABEL}.pkg"
productbuild --distribution "${WORK}/distribution.xml" --package-path "${PKGS}" \
  --resources "${HERE}/resources" ${INSTALLER_ID:+--sign "${INSTALLER_ID}" --timestamp} "${RESULT}"

if [[ -n "${INSTALLER_ID}" && -n "${NOTARY_KEY:-}" ]]; then
  echo "==> Notarize"
  xcrun notarytool submit "${RESULT}" --wait \
    --key "${NOTARY_KEY}" --key-id "${NOTARY_KEY_ID}" --issuer "${NOTARY_ISSUER}"
  xcrun stapler staple "${RESULT}"
fi

ls -lh "${RESULT}"
