#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

# Some shells export C.UTF-8 on macOS, which Miniforge's installer rejects.
if [[ "${LC_ALL:-}" == "C.UTF-8" || "${LC_CTYPE:-}" == "C.UTF-8" || "${LANG:-}" == "C.UTF-8" ]]; then
  export LC_ALL=C
  export LC_CTYPE=C
  export LANG=C
fi

while [[ $# -gt 0 ]]; do
  case "$1" in
    --project_root)
      if [[ $# -lt 2 ]]; then
        echo "missing value for --project_root" >&2
        exit 2
      fi
      PROJECT_ROOT="$2"
      shift 2
      ;;
    *)
      echo "unknown argument: $1" >&2
      exit 2
      ;;
  esac
done

if [[ -n "${VOICER_RUNTIME_ROOT:-}" ]]; then
  RUNTIME_ROOT="${VOICER_RUNTIME_ROOT}"
else
  RUNTIME_ROOT="${HOME}/Library/VOICER/runtime"
fi

if [[ "${RUNTIME_ROOT}" == *" "* ]]; then
  echo "runtime path contains spaces, unsupported by Miniforge installer: ${RUNTIME_ROOT}" >&2
  echo "Set VOICER_RUNTIME_ROOT to a path without spaces (for example: ${HOME}/Library/VOICER/runtime)." >&2
  exit 1
fi

MINIFORGE_DIR="${RUNTIME_ROOT}/miniforge3"
PYTHON_BIN="${MINIFORGE_DIR}/bin/python3"
REQ_FILE="${PROJECT_ROOT}/.tmp/rvc-cli/requirements.txt"

mkdir -p "${RUNTIME_ROOT}"

if [[ ! -x "${PYTHON_BIN}" ]]; then
  if [[ -d "${MINIFORGE_DIR}" ]]; then
    rm -rf "${MINIFORGE_DIR}"
  fi

  ARCH="$(uname -m)"
  case "${ARCH}" in
    arm64|aarch64)
      MF_ARCH="arm64"
      ;;
    x86_64)
      MF_ARCH="x86_64"
      ;;
    *)
      echo "unsupported architecture for bundled runtime: ${ARCH}" >&2
      exit 1
      ;;
  esac

  INSTALLER_URL="https://github.com/conda-forge/miniforge/releases/latest/download/Miniforge3-MacOSX-${MF_ARCH}.sh"
  INSTALLER_PATH="$(mktemp -t voicer_miniforge).sh"

  echo "[voicer] downloading private Python runtime..." >&2
  curl -fsSL "${INSTALLER_URL}" -o "${INSTALLER_PATH}"

  echo "[voicer] installing private Python runtime to ${MINIFORGE_DIR}" >&2
  bash "${INSTALLER_PATH}" -b -p "${MINIFORGE_DIR}" >/dev/null
  rm -f "${INSTALLER_PATH}"
fi

if [[ ! -x "${PYTHON_BIN}" ]]; then
  echo "failed to provision bundled python runtime" >&2
  exit 1
fi

if [[ -x "${MINIFORGE_DIR}/bin/conda" ]]; then
  PY_MAJOR="$("${PYTHON_BIN}" -c 'import sys; print(sys.version_info.major)')"
  PY_MINOR="$("${PYTHON_BIN}" -c 'import sys; print(sys.version_info.minor)')"
  if [[ "${PY_MAJOR}" == "3" && "${PY_MINOR}" -gt 11 ]]; then
    echo "[voicer] pinning runtime python to 3.11 for RVC dependency compatibility..." >&2
    "${MINIFORGE_DIR}/bin/conda" install -y python=3.11 pip setuptools wheel >/dev/null
  fi
fi

if [[ -f "${REQ_FILE}" ]]; then
  if command -v shasum >/dev/null 2>&1; then
    REQ_HASH="$(shasum -a 256 "${REQ_FILE}" | awk '{print $1}')"
  else
    REQ_HASH="default"
  fi

  STAMP_FILE="${MINIFORGE_DIR}/.voicer_rvc_deps_${REQ_HASH}"
  if [[ ! -f "${STAMP_FILE}" ]]; then
    TMP_REQ="$(mktemp -t voicer_rvc_requirements)"

    # Auto-enable faiss on M1/M2/M3 (arm64) — it's well-supported now
    ARCH="$(uname -m)"
    if [[ "${ARCH}" == "arm64" ]]; then
      VOICER_INSTALL_FAISS="${VOICER_INSTALL_FAISS:-1}"
    else
      VOICER_INSTALL_FAISS="${VOICER_INSTALL_FAISS:-0}"
    fi

    if [[ "${VOICER_INSTALL_FAISS}" == "1" ]]; then
      cp "${REQ_FILE}" "${TMP_REQ}"
    else
      grep -vE '^[[:space:]]*faiss-cpu' "${REQ_FILE}" > "${TMP_REQ}"
    fi

    echo "[voicer] installing python dependencies (first run can take a while)..." >&2
    "${PYTHON_BIN}" -m pip install --upgrade pip wheel "setuptools<81" >/dev/null
    "${PYTHON_BIN}" -m pip install -r "${TMP_REQ}"
    rm -f "${TMP_REQ}"
    touch "${STAMP_FILE}"
  fi
fi

# librosa 0.9.x still imports pkg_resources; newer setuptools can omit it.
if ! "${PYTHON_BIN}" -c "import pkg_resources" >/dev/null 2>&1; then
  "${PYTHON_BIN}" -m pip install --upgrade "setuptools<81" >/dev/null
fi

echo "${PYTHON_BIN}"
