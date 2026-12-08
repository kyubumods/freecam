# Freecam

Hides the HUD with F3 and opens a camera panel with F4: a free, locked, following or turning camera.

## Features

- **Hide the HUD:** F3 hides it and brings it back; it still shows while one of the game's menus is open.
- **Camera panel:** F4 slides it in from the right, to pick the camera's mode and speed (1 to 10).
- **Default:** the game's own camera.
- **Freecam:** fly the camera with W A S D, Space (up) and Ctrl (down) and look with the mouse, while your character stands.
- **Locked:** the camera stays where you last flew it, while you move.
- **Follow:** the camera keeps its place beside you as you move.
- **Scenery:** the camera turns slowly round you, and the mouse wheel takes it far out.
- **Camera paths:** in the console (the `` ` `` key), `freecam:path swoop` or `freecam:path show` plays a camera move,
  `freecam:path` on its own explains how to write your own, and Escape gives the camera back.

## Multiplayer

Client-Only

## Requirements

- [Kyubu](https://github.com/kyubumods/kyubu) 1.1.1 or newer

## Getting it

Players install it in the game: choose **Mods** on the title menu (ModManager, which the Kyubu installer adds)
and pick it from the catalog.

## Building

This repository builds against a checkout of the Kyubu repository, with the toolchain Kyubu's
`docs/building.md` describes (MinGW-w64 i686 or MSVC Win32):

```bash
cmake -S <kyubu checkout> -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKYUBU_MODS=<this folder>
cmake --build build --target freecam
```

The built mod is in `build/gameplay-mods/freecam/`, ready to copy into the game's `mods/`.

With `-DKYUBU_BUILD_TESTS=ON` the target `freecam_tests` builds its unit tests (`ctest --test-dir build -R freecam`).

## Licence

MIT, in [LICENSE](LICENSE).
