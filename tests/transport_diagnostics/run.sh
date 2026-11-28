#!/bin/sh
set -eu
test_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$test_dir/../.." && pwd)
build=$(mktemp -d "${TMPDIR:-/tmp}/usbbridge-transport-diagnostics.XXXXXX")
trap 'rm -rf "$build"' EXIT HUP INT TERM
${CXX:-c++} -std=c++20 -pthread -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I"$root/firmware/components/usbipdcpp/usbipdcpp/include" \
  "$test_dir/diagnostics_test.cpp" -o "$build/diagnostics_test"
"$build/diagnostics_test"
