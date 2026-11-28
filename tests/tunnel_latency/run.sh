#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d "${TMPDIR:-/tmp}/bridge-tunnel-latency.XXXXXX")
trap 'rm -rf "$build"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -pthread -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I"$here/../tunnel_host/include" -I"$here/../../firmware/main" \
  "$here/test_latency.c" -o "$build/test_latency"
"$build/test_latency"
