#!/usr/bin/env bash
# Build the self-contained VOICER engine: Python, PyTorch, Applio and the base
# models in one relocatable folder. The installer ships this folder as is, so
# users never download or compile anything.
#
#   engine/build_engine.sh [output dir]     default: build/engine
#
# Needs macOS, uv, git and curl. Builds for the Mac it runs on.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "${HERE}/.." && pwd)"
OUT="${1:-${ROOT}/build/engine}"

PYTHON_VERSION="3.11.15"
# Applio 3.2.9. Its license (MIT) allows commercial use, unlike rvc-cli's.
APPLIO_COMMIT="2614ccdf56ed6672755576f767988f7a20a956a5"
MODELS_URL="https://huggingface.co/IAHispano/Applio/resolve/main/Resources"

[[ "$(uname -s)" == "Darwin" ]] || { echo "The engine has to be built on macOS." >&2; exit 1; }
case "$(uname -m)" in
  arm64)  ARCH=arm64;  PY_ARCH=aarch64 ;;
  x86_64) ARCH=x86_64; PY_ARCH=x86_64 ;;
  *) echo "Unsupported Mac: $(uname -m)" >&2; exit 1 ;;
esac

rm -rf "${OUT}"
mkdir -p "${OUT}"
WORK="$(mktemp -d)"
trap 'rm -rf "${WORK}"' EXIT

echo "==> Python ${PYTHON_VERSION} (${ARCH})"
uv python install --no-bin --install-dir "${WORK}/python" \
  "cpython-${PYTHON_VERSION}-macos-${PY_ARCH}-none"
cp -R "${WORK}/python/cpython-${PYTHON_VERSION}-macos-${PY_ARCH}-none" "${OUT}/python"
PY="${OUT}/python/bin/python3"
rm -f "${OUT}"/python/lib/python3.*/EXTERNALLY-MANAGED

echo "==> Packages"
uv pip install --python "${PY}" --require-hashes --link-mode copy \
  -r "${HERE}/requirements-${ARCH}.lock"

# The OpenMP library in torch 2.7.0 for Apple Silicon is built for macOS 14, although
# the rest of torch runs on macOS 11. scikit-learn has the same library for macOS 11.
if [[ "${ARCH}" == arm64 ]]; then
  SITE="$("${PY}" -c 'import sysconfig; print(sysconfig.get_path("purelib"))')"
  [[ -f "${SITE}/torch/lib/libomp.dylib" ]] || { echo "torch has no libomp.dylib to replace" >&2; exit 1; }
  cp -f "${SITE}/sklearn/.dylibs/libomp.dylib" "${SITE}/torch/lib/libomp.dylib"
fi

echo "==> Applio"
git init -q "${WORK}/applio"
git -C "${WORK}/applio" fetch -q --depth 1 https://github.com/IAHispano/Applio.git "${APPLIO_COMMIT}"
git -C "${WORK}/applio" checkout -q FETCH_HEAD
mkdir -p "${OUT}/rvc/assets"
cp -R "${WORK}/applio/rvc" "${WORK}/applio/core.py" "${WORK}/applio/logs" \
      "${WORK}/applio/LICENSE" "${OUT}/rvc/"
echo '{"model_author": "VOICER"}' > "${OUT}/rvc/assets/config.json"

echo "==> Base models"
fetch() {
  local remote="$1" dest="${OUT}/rvc/rvc/models/$2" expected
  mkdir -p "$(dirname "${dest}")"
  curl -fsSL --retry 5 --retry-all-errors -o "${dest}" "${MODELS_URL}/${remote}"
  expected="$(awk -v f="$2" '$2 == f {print $1}' "${HERE}/models.sha256")"
  if [[ -z "${expected}" ]]; then
    echo "NOT PINNED $(shasum -a 256 "${dest}" | awk '{print $1}')  $2"
    UNPINNED=1
  else
    echo "${expected}  ${dest}" | shasum -a 256 -c -
  fi
}
UNPINNED=0
fetch embedders/contentvec/pytorch_model.bin embedders/contentvec/pytorch_model.bin
fetch embedders/contentvec/config.json       embedders/contentvec/config.json
fetch predictors/rmvpe.pt                    predictors/rmvpe.pt
fetch pretrained_v2/f0G40k.pth               pretraineds/hifi-gan/f0G40k.pth
fetch pretrained_v2/f0D40k.pth               pretraineds/hifi-gan/f0D40k.pth
if [[ "${UNPINNED}" == 1 && -z "${VOICER_ALLOW_UNPINNED:-}" ]]; then
  echo "Add the hashes above to engine/models.sha256 (or set VOICER_ALLOW_UNPINNED=1)." >&2
  exit 1
fi

echo "==> Bridge scripts"
mkdir -p "${OUT}/bridge"
cp "${HERE}"/rvc_*_bridge.py "${HERE}/run_engine.sh" "${OUT}/bridge/"
chmod +x "${OUT}/bridge/run_engine.sh"
{ cat "${ROOT}/VERSION"; echo "${ARCH}"; } > "${OUT}/VERSION"

echo "==> Trim and precompile"
rm -rf "${OUT}"/python/share "${OUT}"/python/lib/{tcl,tk,itcl,thread}* \
       "${OUT}"/python/lib/python3.*/{idlelib,test,turtledemo,ensurepip}
find "${OUT}" -name "*.a" -path "*/config-*" -delete
rm -rf "${OUT}"/python/lib/python3.*/site-packages/torch/include
# The install folder is read-only for users, so bytecode has to ship with it.
"${PY}" -m compileall -q -j 0 --invalidation-mode unchecked-hash "${OUT}/python/lib" "${OUT}/rvc" "${OUT}/bridge" || true

du -sh "${OUT}" "${OUT}"/*
