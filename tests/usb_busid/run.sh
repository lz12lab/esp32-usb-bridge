#!/bin/sh
set -eu
busid_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
busid_root=$(CDPATH= cd -- "$busid_dir/../.." && pwd)
busid_build=$(mktemp -d "${TMPDIR:-/tmp}/usbbridge-busid.XXXXXX")
trap 'rm -rf "$busid_build"' EXIT HUP INT TERM
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I"$busid_dir/include" \
  -I"$busid_root/firmware/components/usbipdcpp/include" \
  -I"$busid_root/firmware/components/usbipdcpp/usbipdcpp/include" \
  "$busid_dir/busid_test.cpp" -o "$busid_build/busid_test"
"$busid_build/busid_test"
