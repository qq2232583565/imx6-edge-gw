#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TARGET_DIR="${SCRIPT_DIR}/lvgl"
VER="8.3.11"
TARBALL="v${VER}.tar.gz"
URL="https://github.com/lvgl/lvgl/archive/refs/tags/${TARBALL}"

if [[ -f "${TARGET_DIR}/lvgl.h" && -d "${TARGET_DIR}/src" ]]; then
    echo "[OK] LVGL ${VER} already exists in ${TARGET_DIR}"
    exit 0
fi

mkdir -p "${TARGET_DIR}"
TMP_TAR="${TARGET_DIR}/${TARBALL}"

echo "[INFO] Downloading LVGL ${VER} from ${URL} ..."
if command -v curl >/dev/null 2>&1; then
    curl -fL --retry 3 -o "${TMP_TAR}" "${URL}"
elif command -v wget >/dev/null 2>&1; then
    wget -O "${TMP_TAR}" "${URL}"
else
    echo "[ERR] Neither curl nor wget found." >&2
    exit 1
fi

echo "[INFO] Extracting LVGL ${VER} ..."
tar -xzf "${TMP_TAR}" --strip-components=1 -C "${TARGET_DIR}"
rm -f "${TMP_TAR}"
ls -lh "${TARGET_DIR}/lvgl.h"
echo "[OK] LVGL ${VER} ready."