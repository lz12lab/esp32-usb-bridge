#!/bin/sh
set -eu
handler_test_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
handler_test_root=$(CDPATH= cd -- "$handler_test_dir/../.." && pwd)
handler_test_build=$(mktemp -d "${TMPDIR:-/tmp}/usbbridge-bulk-handler.XXXXXX")
trap 'rm -rf "$handler_test_build"' EXIT HUP INT TERM
handler_backend="$handler_test_root/firmware/components/usbipdcpp"
handler_core="$handler_backend/usbipdcpp"
${CXX:-c++} -std=c++23 -pthread -Wall -Wextra -Werror \
  -Wno-unused-parameter -Wno-missing-field-initializers \
  -fsanitize=address,undefined -DASIO_STANDALONE \
  -I"$handler_test_dir/include" -I"$handler_backend/include" \
  -I"$handler_core/include" \
  -I"$handler_test_root/firmware/managed_components/espressif__asio/asio/asio/include" \
  "$handler_test_dir/handler_test.cpp" \
  "$handler_backend/src/esp32_handler/Esp32DeviceHandler.cpp" \
  "$handler_backend/src/esp32_handler/Esp32TransferOperator.cpp" \
  "$handler_core/src/protocol.cpp" \
  "$handler_core/src/Device.cpp" "$handler_core/src/Interface.cpp" \
  "$handler_core/src/DeviceHandler/DeviceHandler.cpp" \
  "$handler_core/src/DeviceHandler/GenericTransferOperator.cpp" \
  -o "$handler_test_build/handler_test"
"$handler_test_build/handler_test" "$@"
