#!/bin/sh
set -eu
control_test_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
control_test_root=$(CDPATH= cd -- "$control_test_dir/../.." && pwd)
control_test_build=$(mktemp -d "${TMPDIR:-/tmp}/usbbridge-control-lengths.XXXXXX")
trap 'rm -rf "$control_test_build"' EXIT HUP INT TERM
${CXX:-c++} -std=c++23 -pthread -Wall -Wextra -Werror \
  -Wno-unused-parameter -Wno-missing-field-initializers \
  -fsanitize=address,undefined -DASIO_STANDALONE \
  -I"$control_test_dir/include" \
  -I"$control_test_root/firmware/components/usbipdcpp/include" \
  -I"$control_test_root/firmware/components/usbipdcpp/usbipdcpp/include" \
  -I"$control_test_root/firmware/managed_components/espressif__asio/asio/asio/include" \
  "$control_test_dir/operator_test.cpp" \
  "$control_test_root/firmware/components/usbipdcpp/src/esp32_handler/Esp32TransferOperator.cpp" \
  -o "$control_test_build/operator_test"
"$control_test_build/operator_test"
