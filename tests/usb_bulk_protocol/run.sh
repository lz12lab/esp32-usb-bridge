#!/bin/sh
set -eu
protocol_test_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
python3 "$protocol_test_dir/test_protocol.py"
