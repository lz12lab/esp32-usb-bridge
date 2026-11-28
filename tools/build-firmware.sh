#!/bin/sh
set -eu
PROJECT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
: "${IDF_PATH:?Activate ESP-IDF v5.5.2 first (source its export.sh)}"
VERSION=$(git -C "$IDF_PATH" describe --tags --exact-match 2>/dev/null || true)
if [ "$VERSION" != v5.5.2 ]; then
    echo 'This firmware is validated for ESP-IDF v5.5.2. Use its dedicated environment.' >&2
    exit 1
fi
cd "$PROJECT_DIR/firmware"
python "$IDF_PATH/tools/idf.py" build
