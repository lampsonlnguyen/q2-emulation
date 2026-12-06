# Q2 Emulator Web Edition

M1 is a static landing page, not a working browser emulator. No firmware is distributed.

## Local preview

From the repository root:

```sh
mkdir -p web/assets
for name in window home cover-flow folder; do cp "docs/$name.png" web/assets/; done
python3 -m http.server 8000 --directory web
```

Open http://localhost:8000. Generated assets need not be committed.

## GitHub Pages

In Settings → Pages → Build and deployment, select GitHub Actions. Merge the branch to main, then run the Deploy Q2 web workflow if needed. Expected URL: https://lampsonlnguyen.github.io/q2-emulation/.

M2 will investigate MIPS QEMU-Wasm support and browser isolation requirements. No service worker is installed in M1.

### Ring navigation reference

The emulator uses the bezel and wheel proportions from the supplied ring design. The black finish uses the reference face; the other five finishes use CSS with the same geometry. The live 375 × 320 canvas remains driven by the firmware bridge. Open `runtime/ring.html` for the independent artist/album/track demo; its sample library and synthesized audio are unrelated to the guest SD card.

### Consolidated web development

The performance branch is integrated into main, including guest framebuffer notifications, input batching, simulated hardware and opt-in profiling. The previous deployment guard and ring interface are preserved. The initial static M1 preview is archived at `legacy-preview/`; it does not execute firmware. M2 build and boot fixes are already superseded by the current runtime and CI.
