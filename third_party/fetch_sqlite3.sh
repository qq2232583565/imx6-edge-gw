#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TARGET_DIR="${SCRIPT_DIR}/sqlite3"
ZIP_NAME="sqlite-amalgamation-3450300.zip"
ZIP_PATH="${TARGET_DIR}/${ZIP_NAME}"
URL="https://www.sqlite.org/2024/${ZIP_NAME}"

if [[ -f "${TARGET_DIR}/sqlite3.c" && -f "${TARGET_DIR}/sqlite3.h" ]]; then
    echo "[OK] SQLite3 amalgamation already exists in ${TARGET_DIR}"
    exit 0
fi

mkdir -p "${TARGET_DIR}"
echo "[INFO] Downloading ${URL} ..."
if command -v curl >/dev/null 2>&1; then
    curl -fL --retry 3 -o "${ZIP_PATH}" "${URL}"
elif command -v wget >/dev/null 2>&1; then
    wget -O "${ZIP_PATH}" "${URL}"
else
    echo "[ERR] Neither curl nor wget found." >&2
    exit 1
fi

echo "[INFO] Extracting sqlite3.c and sqlite3.h via python3..."
python3 - "${ZIP_PATH}" "${TARGET_DIR}" <<'PYEOF'
import os
import sys
import zipfile

zip_path, out_dir = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(zip_path, "r") as zf:
    for member in zf.namelist():
        base = os.path.basename(member)
        if base in ("sqlite3.c", "sqlite3.h", "sqlite3ext.h"):
            with zf.open(member) as src, open(os.path.join(out_dir, base), "wb") as dst:
                dst.write(src.read())
PYEOF

rm -f "${ZIP_PATH}"
ls -lh "${TARGET_DIR}/sqlite3.c" "${TARGET_DIR}/sqlite3.h"
echo "[OK] SQLite3 amalgamation ready."