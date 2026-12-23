#!/usr/bin/env bash
# The hash of the sources q2core.wasm and libcurl-q2.so are built from. build.sh writes it; "stamp.sh check" compares.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
now=$(cat build.sh core.h os.h util.c cpu.c interp.inc jit.c fs.c kernel.c sock.inc proc.inc calls.inc guest/build.sh guest/libcurl.c guest/libcurl.map | sha256sum | cut -d' ' -f1)
if [[ "${1:-}" == check ]]; then
  [[ "$(cat ../runtime/q2core.wasm.sha256)" == "$now" ]] || { echo "web/runtime/q2core.wasm or libcurl-q2.so is older than its sources: run web/engine/build.sh" >&2; exit 1; }
else echo "$now" > ../runtime/q2core.wasm.sha256; fi
