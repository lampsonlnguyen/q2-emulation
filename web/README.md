# Q2 Emulator Web Edition

Runs Q2 firmware in the browser: https://lampsonlnguyen.github.io/q2-emulation/. Nothing you open is uploaded.
The deployed site carries copies of the newest Q2 Pod releases, which include Shanling's firmware; none is in git. How it works, and its limits: [engine/README.md](engine/README.md).

## Local preview

    mkdir -p web/assets
    for name in window home cover-flow folder; do cp "docs/$name.png" web/assets/; done
    python3 -m http.server 8000 --directory web

Open http://localhost:8000. Generated assets need not be committed. `docker compose -f compose.web.yml up` works too.

## Layout

- `index.html`: the landing page
- `runtime/`: the emulator page. `boot.js` is its controller, `session.js` input and drawing, `worker.js` and
  `core.js` the running player, `storage.js` the card, settings and saved firmware in this browser
- `runtime/ring.html`: an independent demo of the ring design, with its own sample library
- `engine/`: the source of `runtime/q2core.wasm`
- `legacy-preview/`: the first static preview, kept for reference

Pushing to `main` deploys the site. The earlier QEMU-Wasm runtime was removed after commit `baab03d`.
