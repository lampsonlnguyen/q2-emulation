#!/usr/bin/env bash
# Builds the emulator's own MIPS library. Usage: guest/build.sh [output]
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"
out="${1:-../../runtime/libcurl-q2.so}"; obj=$(mktemp); trap 'rm -f "$obj"' EXIT
clang --target=mipsel-linux-gnu -march=mips32r2 -mabi=32 -mfp64 -mnan=2008 -mabs=2008 -O2 -fPIC -ffreestanding -fno-builtin -fno-stack-protector -Wall -c libcurl.c -o "$obj"
ld.lld -m elf32ltsmip -shared --hash-style=sysv --version-script=libcurl.map -soname libcurl.so.4 -s "$obj" -o "$out"
# every program has libc; nothing else may be needed
if nm -uD "$out" | grep -E " __"; then echo "needs more than libc" >&2; exit 1; fi
ls -l "$out"
