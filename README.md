# SKREWELL — web

A browser version of SKREWELL, the M-VAVE FM-1 firmware: a self-modulating drone and texture instrument rebuilt from **Skrewell** for Native Instruments Reaktor 5, designed by **Alexander Potekhin aka Lazyfish**. The instrument's design and its 89 Bank 1 presets are his.

`index.html` is the whole app: one page, the engine inside it as WebAssembly, running in an AudioWorklet. Serve it over http(s) (opened as a file, browsers refuse the audio worklet).

- A full-screen scope behind everything; 8 functions × 8 channels with DRAW / WRAP / RAND, the three modes, OSC / FILTER / DELAY / FLOW.
- Reverb as a send or an insert, with a low cut / high cut on its return; glue compressor.
- The 89 presets of the original's Bank 1, in 6 octaves of 16, each with 8 scenes. A preset is the instrument (its hidden ranges and FLOW settings, locked); a scene is everything on the panel: mode, faders, knobs, FX + GLO (or keep those global) and its loop. A preset's hidden settings never change: you save scenes (SAVE, then a scene). Tapping a preset plays the scene last played in it; holding a preset 1 s brings back the original's settings, ready to save as a scene.
- REC: record moves (only the controls you touch), loop, overdub; hold to clear.
- Tap the scope for a full-screen scope, tap again for the controls. Tap the SKREWELL title for settings (FX + GLUE per scene or global, MORPH time) and the info page, which explains every control.

## Build

`./build.sh` compiles `engine/` with clang (target wasm32, no libc) and writes `index.html` from `src/app.html`.

- `engine/` is the FM-1 firmware's engine (`app/dsp/`) and fm1-base's `fastmath.h` (MPL-2.0).
- `src/wasm_glue.c` is the API the page calls.

- `src/verb_fit.h` keeps the reverb inside its buffer above 44.1 kHz (the web app and the iOS app; the FM-1 doesn't need it).

## iOS app

`ios/` is the same page in a web view, with the engine played natively (`ios/Skrewell/Audio`). `native-bridge.js`, injected by the app, stands in for the AudioWorklet; `index.html` doesn't know about it.

- Build: `brew install xcodegen`, then in `ios/`: `xcodegen generate` and `xcodebuild -project Skrewell2.xcodeproj -scheme Skrewell2 -destination 'generic/platform=iOS Simulator' build`.
- Tests: `ios/tests/host_test.sh` (native audio against `worklet.js`, bit for bit), `node ios/tests/bridge_test.mjs` (the page and the bridge in a browser; needs Playwright).
- A push to this branch that changes `ios/`, `engine/`, `src/` or `index.html` builds and uploads to TestFlight (GitHub's Intel Macs, the newest Xcode there). Or, on the Mac: double-click `ios/Upload to TestFlight.command`.
- Settings app > Skrewell2: the audio buffer (64 / 128 / 256 frames) and the debug view (`?debug`).

Port by Shai Levy. Published with the permission of Alexander Potekhin aka Lazyfish.
