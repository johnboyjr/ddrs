# DDR S in the browser

Runs the iPhone game **DDR S** (European version 1.1.5) in a web browser, from the player's own `.ipa`.
This repository holds only our code: the page, a runtime (`rt.wasm`) and an ARM-to-WebAssembly translator
that runs in the browser. No part of the game is here, and the site never sends the game anywhere:
each player picks their own `.ipa`, the page builds the game from it on their device and keeps it there.

## For players
1. Have your own **DDR S `.ipa`, European version 1.1.5, decrypted** (the page checks the version).
2. Open the site (iPhone: Safari) and tap **Choose .ipa**. The first time, the game is built (a few seconds).
3. Tap the screen for sound. iPhone: **Share > Add to Home Screen** for full screen.
4. The **options** button (top left) has Timing (-/+), Quality (Balanced / Sharp), Unlock all songs, and the log to
   send when reporting a problem.

Controls: tap to highlight, tap again (or double-tap) to confirm; tap the highlighted song to start it.

## Putting it on GitHub Pages
1. Create a repository and upload everything in this folder (keep `.gitignore`).
2. Repository **Settings > Pages**: Source **Deploy from a branch**, branch **main**, folder **/ (root)**, Save.
3. After a minute the site is at `https://<your name>.github.io/<repository>/`.
It must be served over https (GitHub Pages is): that is what lets the iPhone keep the `.ipa`, go full screen
and use tilt for Shake Mode.

## Custom songs
`src/patcher` is a Windows tool that makes a new copy of your `.ipa` with your own StepMania songs in
existing song slots (see its READ ME). Pick that copy on the page.

## Source
- `src/rt` - the runtime (C, built with `src/tools/build-rt.sh`: clang for wasm32 + wasm-ld). It stands in for
  iOS: Objective-C, Foundation, UIKit, OpenGL ES 1.1 (`gles1.js`, on WebGL), OpenAL / AudioQueue (Web Audio).
- `translate.js`, `macho.js`, `game.js` - read the game's program in the browser and translate it to WebAssembly.
- `songs.js` - applies the custom song list written by the patcher.
- `src/tools/build.sh` builds a translated game with clang instead (for testing): its output contains the game
  and must not be shared (it is in `.gitignore`).
