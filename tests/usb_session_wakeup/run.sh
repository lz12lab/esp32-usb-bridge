#!/bin/sh
set -eu
wakeup_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
python3 "$wakeup_dir/test_wakeup.py"
