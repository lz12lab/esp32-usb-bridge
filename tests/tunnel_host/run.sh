#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
firmware="$here/../../firmware/main"
build=$(mktemp -d "${TMPDIR:-/tmp}/bridge-tunnel-host.XXXXXX")
trap 'rm -rf "$build"' EXIT HUP INT TERM
openssl_root=${OPENSSL_ROOT:-/opt/homebrew/opt/openssl@3}
if [ -d "$openssl_root/include" ]; then
  include="-I$openssl_root/include"
  lib="-L$openssl_root/lib"
  openssl="$openssl_root/bin/openssl"
else
  include=""
  lib=""
  openssl=openssl
fi
"$openssl" req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes \
  -subj /CN=localhost -days 1 -keyout "$build/key.pem" -out "$build/cert.pem" 2>/dev/null
${CC:-cc} -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -pthread \
  $include -I"$here/include" -I"$firmware" \
  "$here/host_tunnel.c" "$firmware/tunnel_auth.c" "$firmware/pairing_gate.c" "$firmware/discovery_protocol.c" "$firmware/bridge_discovery.c" "$here/host_shim.c" \
  $lib -lssl -lcrypto -o "$build/bridge_tunnel_host"
python3 "$here/test_tunnel.py" "$build/bridge_tunnel_host" "$build/cert.pem" "$build/key.pem" "$@"
