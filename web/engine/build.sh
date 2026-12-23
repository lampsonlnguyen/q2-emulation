#!/usr/bin/env bash
# Builds the core with clang and wasm-ld (no Emscripten, no libc). Usage: build.sh [output.wasm]
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"
out="${1:-../runtime/q2core.wasm}"; src="${Q2_SRC:-util.c cpu.c jit.c fs.c kernel.c}"
clang --target=wasm32 -O3 -std=gnu11 -ffreestanding -fno-builtin -nostdlib -fno-strict-aliasing -fwrapv \
  -mbulk-memory -mnontrapping-fptoint -msign-ext -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-parentheses \
  -Wl,--no-entry -Wl,--export-table -Wl,--growable-table -Wl,-z,stack-size=1048576 -Wl,--stack-first -Wl,--export=__stack_pointer -Wl,--strip-debug \
  $src -o "$out"
[[ -n "${Q2_SRC:-}" || -n "${1:-}" ]] || { guest/build.sh; test/stamp.sh; }
ls -l "$out"
