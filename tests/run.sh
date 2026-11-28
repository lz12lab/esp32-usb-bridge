#!/bin/sh
set -eu
export DOTNET_CLI_HOME="${DOTNET_CLI_HOME:-${TMPDIR:-/tmp}/usbbridge-dotnet-cli}"
export DOTNET_GENERATE_ASPNET_CERTIFICATE=false
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=$(mktemp -d "${TMPDIR:-/tmp}/usbbridge-tests.XXXXXX")
trap 'rm -rf "$OUT"' EXIT INT TERM
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$ROOT/firmware/main" \
 "$ROOT/tests/tunnel_auth_test.c" "$ROOT/firmware/main/tunnel_auth.c" -o "$OUT/auth"
"$OUT/auth"
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$ROOT/firmware/main" \
 "$ROOT/tests/platform_validation_test.c" "$ROOT/firmware/main/platform_validation.c" -o "$OUT/platform"
"$OUT/platform"
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$ROOT/firmware/main" \
 "$ROOT/tests/pairing_gate_test.c" "$ROOT/firmware/main/pairing_gate.c" "$ROOT/firmware/main/platform_validation.c" -o "$OUT/gate"
"$OUT/gate"
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$ROOT/firmware/main" \
 "$ROOT/tests/discovery_protocol_test.c" "$ROOT/firmware/main/discovery_protocol.c" -o "$OUT/discovery"
"$OUT/discovery"
c++ -std=c++17 -pthread -Wall -Wextra -Werror -fsanitize=address,undefined \
 -I"$ROOT/firmware/components/usbipdcpp/include" "$ROOT/tests/transfer_budget_test.cpp" -o "$OUT/budget"
"$OUT/budget"
sh "$ROOT/tests/transport_diagnostics/run.sh"
sh "$ROOT/tests/tunnel_latency/run.sh"
"$ROOT/tests/usb_busid/run.sh"
"$ROOT/tests/usb_control_lengths/run.sh"
sh "$ROOT/tests/usb_session_wakeup/run.sh"
sh "$ROOT/tests/usb_bulk_protocol/run.sh"
sh "$ROOT/tests/usb_bulk_operator/run.sh"
sh "$ROOT/tests/usb_bulk_handler/run.sh"
python3 "$ROOT/tests/platform_microlink_keys.py"
node "$ROOT/tests/setup_page_test.cjs"
"$ROOT/tests/tunnel_host/run.sh"
if [ -n "${DOTNET:-}" ]; then
 "$DOTNET" run --project "$ROOT/windows/Tests" -c Release --no-restore
elif command -v dotnet >/dev/null 2>&1; then
 dotnet run --project "$ROOT/windows/Tests" -c Release --no-restore
else
 echo 'Windows core tests NOT RUN: set DOTNET or install .NET 10 SDK.' >&2
 exit 2
fi
