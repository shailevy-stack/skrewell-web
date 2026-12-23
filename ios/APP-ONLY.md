# SKREWELL2 only: changes not in the web version

From 2026-12-23 (after TRANSFER), the page's changes go to SKREWELL2 only, on the `ios-app` branch. The web version (`main`, GitHub Pages) stays as it is. This list is what to bring across if the web version is ever levelled up. Each entry names its commit on `ios-app`.

| Date | Change | Where |
|---|---|---|
| 2026-12-23 | **Lines play on with the screen off.** The page hands its automation lines to the app when hidden (`linesSnapshot`, closing a take first) and takes them back where they are (`linesResync`); the app plays them meanwhile (`ios/Skrewell/Audio/skr_lines.c`, the page's `recPlay` in C, identical to 1e-6). In a browser it does nothing (`window.__skrewellNative`). | `3698a5f`, page part `a25a530` (removed from `main` again) |
| 2026-12-23 | **Unsaved scene breathes.** A hand change over the playing scene (a control, a new or cleared line, the reverb's SEND/INSERT, the glue's ratio) makes the scene's cell and its tag in the title row breathe, until the scene is stored (into itself or another) or another scene or preset is recalled. Lines playing don't count. | `src/app.html`: `markUnsaved` / `clearUnsaved` |
| 2026-12-23 | **Hold SAVE (1 s): store into the playing scene,** as SAVE + that scene; a bar fills while held. On ORIG, holding arms SAVE instead. A tap still arms. Every store flashes the scene it went into. | `src/app.html`: the SAVE handler, `sceneFlash` |
| 2026-12-23 | **Title row stays pinned:** no rubber band at the ends (`overscroll-behavior: none`; the app's web view doesn't bounce). | `src/app.html`, `ios/Skrewell/Web/WebView.swift` |
| 2026-12-23 | **Wording for an app:** "Saved in the app", "Everything you save stays in the app", TRANSFER's help names the web version, "AUDIO NOT AVAILABLE". | `src/app.html` |
| 2026-12-23 | Debug view (app): the page's drawing rate (fps). The app allows ProMotion rates (`CADisableMinimumFrameDurationOnPhone`). | `ios/Skrewell/Web/native-bridge.js`, `ios/project.yml` |

In both (before the split): TRANSFER (Copy / Paste / Save / Open of the stored scenes, newer wins). It stays in the web version, because that's where scenes are exported from.

**Branches:** don't merge `main` into `ios-app` any more: `main` has the hand-over reverted (`87d6db4`), and a merge would take it out of the app. Bring single web fixes across with `git cherry-pick` instead.
