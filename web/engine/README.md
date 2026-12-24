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
    node web/engine/test/net.mjs update.tar      # the Q2's internet, against a pretend one

`web/runtime/q2core.wasm` is kept in git, so the site needs no build step. CI rebuilds and tests it, and fails
when it is older than its sources. Raise `VERSION` in `runtime/boot.js`, with the `?v=` numbers beside it,
when runtime files change.

## Known limits

- A song opens in the stock player but does not advance, as in the desktop emulator.
- The Q2's Wi-Fi is this browser's internet, for web requests only (below). Programs that open connections
  of their own (Tidal, the YouTube and Plex apps, AirPlay) cannot connect, and neither can a request to a site
  that does not let web pages read it.
- Bluetooth finds nothing. Reads and writes outside a program's memory are not always caught.
- Two processes that map the same file shared and writable do not see each other's writes (no case is known).

## Internet

A page cannot open a network connection, only ask for a web address with `fetch()`. The firmware and most card
apps make their web requests with the Q2's libcurl, so at boot `core.js` puts another library in its place:
`guest/libcurl.c`, built by `guest/build.sh` to `../runtime/libcurl-q2.so`. It writes each request to
`/dev/q2net`, the core hands it to the page's worker, and `../runtime/net.js` makes it. The browser does the
names, TLS and redirects.

- The browser lets the page read an answer only if the site allows it (CORS). GitHub's API and raw files do;
  its release files do not, so for those the page asks the person to download the file and choose it.
- `github.com/X/releases/latest`, which the firmware asks for versions, is answered from GitHub's API. That
  allows 60 requests an hour, so its answers are kept for an hour.
- Only `https` addresses on the public internet: `http` becomes `https`, and local addresses are refused.
- The browser sends no cookies, and its own `User-Agent`.
- The Wi-Fi is switched on and joined at each boot. "Wi-Fi: use this browser's internet" on the page turns all of this off.

## Firmware on the site

`fetch-firmware.mjs` runs as the site is deployed. It copies the six newest Q2 Pod releases from DiamondBond's
GitHub to `runtime/firmware/`, each checked against GitHub's SHA-256, so the page can fetch, save and start them
in one press. `watch-firmware.yml` checks every ten minutes, when GitHub runs it on time, and deploys again when there is a new release; until then the page offers it as a manual download. Older versions, and copies of the site
without that folder, use a manual download. The files are not in git.
