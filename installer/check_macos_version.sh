#!/usr/bin/env bash
# Fails if any program or library in a folder needs a newer macOS than ours.
#
#   installer/check_macos_version.sh <major version> <folder>...
set -euo pipefail
WANTED="$1"
shift

LIST="$(mktemp)"
trap 'rm -f "${LIST}"' EXIT

# otool complains about scripts and data files, which is fine.
find "$@" -type f \( -perm -u+x -o -name "*.so" -o -name "*.dylib" \) -print0 \
  | { xargs -0 -n 50 otool -l 2>/dev/null || true; } \
  | awk '
      /^[^ \t].*:$/                    { file = $0; old = 0 }
      $1 == "cmd"                      { old = ($2 == "LC_VERSION_MIN_MACOSX") }
      $1 == "minos" || (old && $1 == "version") { print $2, file }' > "${LIST}"

echo "Checked $(wc -l < "${LIST}" | tr -d ' ') programs and libraries for macOS ${WANTED}"
[[ "$(wc -l < "${LIST}")" -ge 100 ]] || { echo "::error::Too few files found to trust this check"; exit 1; }

if awk -v wanted="${WANTED}" '{ split($1, v, "."); if (v[1] > wanted) { print; bad = 1 } } END { exit !bad }' "${LIST}"; then
  echo "::error::The files above do not run on macOS ${WANTED}"
  exit 1
fi
