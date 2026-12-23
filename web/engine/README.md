# The web edition's core

Runs the Q2's own MIPS programs directly in WebAssembly. There is no emulated board and no Linux kernel: the
core executes the programs and answers their system calls itself. It replaced a QEMU-Wasm build that booted
a whole virtual PC first.

| | QEMU-Wasm (CI, December 2026) | this core |
|---|---|---|
| Boot to first picture | about 70 s | about 1.5 s |
| Wheel to screen | 2 to 15 s, or not within 15 s | about 80 ms |
| Integer work | not measured | 1.3 to 3.4 G instructions/s (a real Q2: 1.0 to 1.3) |

The right column was measured on a 2.1 GHz Xeon with firmware 2.0.7. The first two rows are from Chrome.

## Files

- `cpu.c`, `interp.inc`: the interpreter (MIPS32r2, 64-bit FPU registers, NaN2008). A second copy logs what
  each store overwrites, for a forked child that still borrows its parent's memory.
- `jit.c`: compiles code that has run 24 times to WebAssembly. A region is one function's visited code, up to
  its calls. Guest registers become locals, and loops become real WebAssembly loops.
- `fs.c`: the firmware's LZO SquashFS, read in place, under an in-memory file system.
- `kernel.c`, `calls.inc`, `sock.inc`, `proc.inc`: processes, threads, signals, futexes, files, sockets,
  `/proc`, the pretend Wi-Fi and the Q2's devices (screen, keys, touch, wheel, MCU, sound).
- `../runtime/core.js` loads the core and lays out the firmware; `worker.js` runs it off the page's thread.

One host thread runs every guest thread in turn, so it needs no shared memory and no cross-origin isolation.
A system call that has to wait is made again when something has happened, so each is written once, without
waiting inside.

## Building and checking

    web/engine/build.sh                          # clang and wasm-ld, nothing else
    node web/engine/test/cpu.mjs 0 200           # random programs against QEMU
    node web/engine/test/firmware.mjs update.tar # boot, wheel, saved settings

`web/runtime/q2core.wasm` is kept in git, so the site needs no build step. CI rebuilds and tests it, and fails
when it is older than its sources. Raise `VERSION` in `runtime/boot.js`, with the `?v=` numbers beside it,
when runtime files change.

## Known limits

- A song opens in the stock player but does not advance, as in the desktop emulator.
- No network leads out of the browser, so the App Store and streaming cannot connect.
- Bluetooth finds nothing. Reads and writes outside a program's memory are not always caught.
- Two processes that map the same file shared and writable do not see each other's writes (no case is known).
