#!/usr/bin/env bash
set -euo pipefail

# 自动定位仓库根目录（无论从仓库根目录还是 scripts/ 目录执行都不会找错路径）
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

BIN_PATH="${REPO_ROOT}/build-arm/imx6-edge-gw"
NFS_TARGET_DIR="${NFS_TARGET_DIR:-$HOME/nfs_root/imx6-edge-gw}"

if [[ ! -f "${BIN_PATH}" ]]; then
    echo "[ERROR] ARM binary not found: ${BIN_PATH}" >&2
    echo "        Run: cmake -S . -B build-arm -DCMAKE_TOOLCHAIN_FILE=cmake/arm-imx6ull-toolchain.cmake && cmake --build build-arm" >&2
    exit 1
fi

if ! file "${BIN_PATH}" | grep -q "ARM"; then
    echo "[ERROR] Refusing to deploy non-ARM binary:" >&2
    file "${BIN_PATH}" >&2
    exit 1
fi

mkdir -p "${NFS_TARGET_DIR}"
cp -f "${BIN_PATH}" "${NFS_TARGET_DIR}/imx6-edge-gw"

echo "[OK] Deployed to ${NFS_TARGET_DIR}/imx6-edge-gw"
echo "     Run on board: /mnt/nfs/imx6-edge-gw/imx6-edge-gw"