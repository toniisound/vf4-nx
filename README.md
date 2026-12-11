# VF4 Final Tuned NX

A Nintendo Switch port (homebrew `.nro`, deko3d) of
[djanice1980/VF4-Final-Tuned-Rev-B-Recomp](https://github.com/djanice1980/VF4-Final-Tuned-Rev-B-Recomp),
the native recompilation of *Virtua Fighter 4 Final Tuned (Ver. B)* (Sega AM2, Naomi 2).

**Work in progress.** This repository contains no game code or data. The game is
translated to C on your PC from **your own** MAME `vf4tuned` set
(`gds-0036f.chd` + `vf4tuned.zip`) and compiled with devkitA64. Never share the
`build/` folder or the resulting `.nro`.

## Building (WSL / Linux)

1. Install devkitPro with `switch-dev` and `deko3d` (`sudo dkp-pacman -S switch-dev deko3d`).
2. `git clone https://github.com/djanice1980/VF4-Final-Tuned-Rev-B-Recomp upstream && git -C upstream checkout $(cat UPSTREAM_COMMIT)`
3. `sh tools/apply_patches.sh`
4. `python3 -I tools/prepare.py --set /path/to/your/set`
5. `bash tools/build_uam.sh`: the shader compiler with the Maxwell scheduling fixes (devkitPro's own uam
   makes shaders the console's GPU fails on; `make UAM=/path/to/uam` takes another build of the fixed one)
6. `make -j$(nproc) && make dist`
7. Copy `dist/switch` to the root of the SD card and launch from the hbmenu in
   **title takeover** (hold R while opening a game): the game needs more memory than applet mode gives.

## Controls (by position, the PS2 layout)

Y guard · X / B punch · A kick · L P+G · R P+K · ZL P+K+G · ZR K+G · + start · − coin

**R3** (right stick click): the quick menu. Up/down picks the row, left/right changes it, R3 closes
it and saves the choices into `settings.txt`. While it is open player 1's buttons do not reach the game.
- **Graphics**: *Dynamic* (the default: the 3D between 360 and 720 lines, the highest the GPU holds
  at 60 fps, measured every frame) or held at 960 (2×, shown at 720) / 720 / 648 / 576 / 504 / 480 / 432 / 360.
- **FPS**: the frame counter in the top left corner.

Hold **−** alone for 3 s to show or hide the frames a second (top left). **L3 + R3**: service button.
**+ − L R** together: back to the hbmenu. **+** and **−** held 1 s: test menu.

## Settings

`sdmc:/switch/vf4-nx/user/settings.txt`, one `key=value` a line (all optional):

| key | values | |
|---|---|---|
| `renderer` | `gpu` (default), `cpu` | who draws the picture: the GPU (deko3d) or the CPU's software rasterizer (much slower) |
| `resolution` | `dynamic` (default), `960`, `720`, `648`, `576`, `504`, `480`, `432`, `360` | the GPU picture's height (the quick menu, R3, sets it); the old `scale=N` still reads as N × 480 |
| `lighting` | `gpu` (default), `cpu` | the 3D lights by the GPU's vertex shader or by the CPU |
| `every` | `1` (default)–`4` | frame skip: the screen drawn every Nth frame |
| `detail` | `full` (default), `low` | `low` leaves out the stages' audience and falling leaves (less work a frame) |
| `language` | `japanese` (default), `english` | the game's card and network messages in English (upstream's translation) |
| `fps` | `0` (default), `1` | the frames a second shown from the start |
| `profile` | `N` | sample the emulation thread from vertical blank N into `profile.txt` (`tools/profile.py`) |
| `async` | `1` (default), `0` | the scene's geometry for the GPU made on a core of its own while the game runs on (`0`: on the game's thread, as before) |
| `hash` | `0`, `1` | log a hash of the machine and one of the sound every 600 vertical blanks (to compare builds) |
| `shot` | `N` | save the pictures of vertical blanks N to N+2 as PPM files |
| `gpucheck` | `0`, `1` | check every GPU frame on the CPU first (out-of-range indices) and log what is wrong |
| `gpustage` | `0`, `1` | draw the GPU scene in parts, one more every 60 frames (to find which part a console's GPU fails at) |

`make dist` also builds `vf4-nx-debug.nro`: the same game linked with deko3d's debug library,
which checks every GPU command and writes what is wrong into `vf4-nx.log`. When the GPU
fails, either build now writes deko3d's error and the last frame into the log and closes
cleanly (the backup is saved) instead of crashing.

The game never changes the clocks: set them with sys-clk if you want.

## Credits

djanice1980 for the VF4 Final Tuned recompilation and its runtime; switchbrew (libnx) and fincs (deko3d).

## Donations

This emulator is completely free and open-source. Optional donations to support the development are always welcome:

[![Ko-fi](https://img.shields.io/badge/Ko--fi-toniisound-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/toniisound)
[![PayPal](https://img.shields.io/badge/PayPal-toniisound-00457C?style=for-the-badge&logo=paypal&logoColor=white)](https://paypal.me/toniisound)
