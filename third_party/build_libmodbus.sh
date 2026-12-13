#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORK_DIR="${SCRIPT_DIR}/libmodbus"
VER="3.1.10"
TARBALL="libmodbus-${VER}.tar.gz"
SRC_DIR="${WORK_DIR}/libmodbus-${VER}"
PREFIX_X86="${WORK_DIR}/install-x86"
PREFIX_ARM="${WORK_DIR}/install-arm"

ARM_HOST="arm-linux-gnueabihf"
ARM_GCC="$(command -v ${ARM_HOST}-gcc || true)"
if [[ -z "${ARM_GCC}" ]]; then
    echo "[ERR] ${ARM_HOST}-gcc not found in PATH!" >&2
    exit 1
fi

download_file() {
    local url="$1"
    local dst="$2"
    if command -v curl >/dev/null 2>&1; then
        curl -fL --retry 2 -o "${dst}" "${url}"
    elif command -v wget >/dev/null 2>&1; then
        wget -O "${dst}" "${url}"
    else
        echo "[ERR] Neither curl nor wget found." >&2
        return 1
    fi
}

if [[ -f "${PREFIX_X86}/lib/libmodbus.a" && -f "${PREFIX_ARM}/lib/libmodbus.a" ]]; then
    echo "[OK] libmodbus (x86 & ARM) already built in ${WORK_DIR}"
    exit 0
fi

mkdir -p "${WORK_DIR}"

if [[ ! -f "${WORK_DIR}/${TARBALL}" ]]; then
    echo "[INFO] Downloading ${TARBALL} ..."
    URL1="https://github.com/stephane/libmodbus/releases/download/v${VER}/${TARBALL}"
    URL2="https://libmodbus.org/releases/${TARBALL}"
    if ! download_file "${URL1}" "${WORK_DIR}/${TARBALL}"; then
        echo "[WARN] GitHub release download failed, trying ${URL2} ..."
        rm -f "${WORK_DIR}/${TARBALL}"
        download_file "${URL2}" "${WORK_DIR}/${TARBALL}"
    fi
fi

rm -rf "${SRC_DIR}"
tar -xzf "${WORK_DIR}/${TARBALL}" -C "${WORK_DIR}"

# 1) 编译宿主机 x86 静态库
echo "[INFO] Building libmodbus ${VER} for x86_64 ..."
mkdir -p "${WORK_DIR}/build-x86"
pushd "${WORK_DIR}/build-x86" >/dev/null
"${SRC_DIR}/configure" \
    --prefix="${PREFIX_X86}" \
    --enable-static \
    --disable-shared \
    --disable-tests \
    CFLAGS="-O2 -std=gnu99"
make -j"$(nproc)"
make install
popd >/dev/null

# 2) 交叉编译 i.MX6ULL ARM 静态库（解决 rpl_malloc 与 GCC 4.9.4 gnu99 坑）
echo "[INFO] Cross-compiling libmodbus ${VER} for ${ARM_HOST} (${ARM_GCC}) ..."
mkdir -p "${WORK_DIR}/build-arm"
pushd "${WORK_DIR}/build-arm" >/dev/null
"${SRC_DIR}/configure" \
    --host="${ARM_HOST}" \
    --prefix="${PREFIX_ARM}" \
    --enable-static \
    --disable-shared \
    --disable-tests \
    ac_cv_func_malloc_0_nonnull=yes \
    ac_cv_func_realloc_0_nonnull=yes \
    CFLAGS="-O2 -std=gnu99"
make -j"$(nproc)"
make install
popd >/dev/null

rm -rf "${WORK_DIR}/build-x86" "${WORK_DIR}/build-arm" "${SRC_DIR}" "${WORK_DIR}/${TARBALL}"
echo "[OK] Built x86 & ARM static libraries:"
ls -lh "${PREFIX_X86}/lib/libmodbus.a" "${PREFIX_ARM}/lib/libmodbus.a"