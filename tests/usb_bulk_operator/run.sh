#!/bin/sh
set -eu
bulk_test_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
bulk_test_root=$(CDPATH= cd -- "$bulk_test_dir/../.." && pwd)
bulk_test_build=$(mktemp -d "${TMPDIR:-/tmp}/usbbridge-bulk-operator.XXXXXX")
trap 'rm -rf "$bulk_test_build"' EXIT HUP INT TERM
${CXX:-c++} -std=c++23 -pthread -Wall -Wextra -Werror \
  -Wno-unused-parameter -Wno-missing-field-initializers \
  -fsanitize=address,undefined -DASIO_STANDALONE \
  -I"$bulk_test_root/tests/usb_control_lengths/include" \
  -I"$bulk_test_root/firmware/components/usbipdcpp/include" \
  -I"$bulk_test_root/firmware/components/usbipdcpp/usbipdcpp/include" \
  -I"$bulk_test_root/firmware/managed_components/espressif__asio/asio/asio/include" \
  "$bulk_test_dir/operator_test.cpp" \
  "$bulk_test_root/firmware/components/usbipdcpp/src/esp32_handler/Esp32TransferOperator.cpp" \
  -o "$bulk_test_build/operator_test"
"$bulk_test_build/operator_test"
