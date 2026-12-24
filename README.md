# Mediocre Launcher for PS Vita

A launcher that runs the Android versions of Mediocre's games on the PS Vita.
It loads a game's ARMv7 library straight out of your own APK and gives it a
small imitation of the Android NDK to run against: a native activity and
input queue, the asset manager, OpenSL ES, EGL and OpenGL ES 2 (through
[vitaGL](https://github.com/Rinnegatamante/vitaGL)).

No game code or data is included. You need your own copies of the games.

## Games

| Game | Library | State |
| ---- | ------- | ----- |
| Granny Smith (Free 1.2.0, full 1.3.7) | `libgrannysmith.so` | Plays in the test harness |
| Does Not Commute (1.5.5) | `libcommute.so` | Plays in the test harness |
| Sprinkle (1.7.2) | `libsprinkle.so` | Plays in the test harness |
| Sprinkle Islands (1.1.5) | `libsprinkle2.so` | Plays in the test harness |
| anything else | any | Listed as "(untested)" and attempted |

Every `.apk` in the data folder is listed, identified by the library it
carries. A game the launcher does not know is started with pointer-only
controls; if it needs something from the system that is not provided, the
launcher says so and lists what is missing in the log instead of crashing.

## Status

**Not yet run on real hardware.** The same shim code has been exercised on a
PC by running the games' libraries under `qemu-arm` (see [Test harness](#test-harness)):
Granny Smith boots, renders the menus and the first level with Mesa's software
GLES2, takes touch and button input, plays audio and writes its save file.
What that cannot cover is everything Vita-specific: vitaGL and its shader
translator, kubridge, the Vita's libc, memory budget and performance. Expect
the first run on a console to need fixes; `ux0:data/mediocre/log.txt` is
written on every start to help with that.

## Installing

1. Install [kubridge](https://github.com/bythos14/kubridge/releases) (`kubridge.skprx`
   under `*KERNEL` in your taiHEN config) and reboot.
2. Make sure `ur0:data/libshacccg.suprx` is present (the shader compiler;
   [ShaRKBR33D](https://github.com/Rinnegatamante/ShaRKBR33D/releases) installs it).
3. Install `MediocreLauncher.vpk` with VitaShell.
4. Copy your `.apk` files into `ux0:data/mediocre/`. Any file names work and
   nothing needs to be unpacked. With one APK there the game starts
   directly; with several you get a list. Saves go to a folder per game
   inside `ux0:data/mediocre/`.

## Controls (Does Not Commute, Sprinkle, Sprinkle Islands)

These games have gamepad support of their own, from their Android TV and
Shield versions, and the buttons are passed to them as such: d-pad or left
stick to steer or aim and to move through menus, Cross to confirm (and to
spray in the Sprinkle games), Circle to go back, Start for the pause menu.
Square, Triangle, L and R arrive as X, Y, L1 and R1. The touch screen works
as well (one finger at a time in Does Not Commute).

Does Not Commute: there is no shop on the Vita, so the premium features
(checkpoints) are switched on.

## Controls (Granny Smith)

| Vita        | In menus                         | While playing              |
| ----------- | -------------------------------- | -------------------------- |
| D-pad       | Jump to the next option          | –                          |
| Left stick  | Move the pointer freely          | –                          |
| Cross       | Click the option / under pointer | Jump                       |
| Circle      | Back                             | Left item button           |
| Triangle    | –                                | Right item button          |
| R / L       | –                                | Jump / cane                |
| Square      | –                                | Restart the level          |
| Start       | Back                             | Pause                      |

The game's menus only understand touches, so there is a pointer and Cross
taps under it. The d-pad makes it jump between the things that can be tapped
and draws a ring around the one it is on; the left stick moves it freely for
everything else (dragging the map, for instance). The pause menu counts as a
menu. The touchscreen keeps working as on a phone, and the buttons used while
playing press the game's own on-screen controls.

## Updates

When the Vita is online, the launcher looks at this repository's newest
release on start and offers to install it if it is newer than what is
running (Cross to update, Circle to skip). Games and saves are not touched.
Each push is built and released by `.github/workflows/release.yml`; the build
number is the number of commits. This needs the releases to be publicly
downloadable. The download is not verified beyond being a launcher package,
as the Vita has no certificate store to check the server against.

To build without the updater, configure with `-DUPDATE_REPO=`.

## Building

With [VitaSDK](https://vitasdk.org) installed (including the `vitaGL`,
`vitaShaRK`, `kubridge`, `mathneon`, `curl` and `openssl` packages):

```sh
cmake -S . -B build
cmake --build build
```

This produces `build/MediocreLauncher.vpk`. `tools/make_livearea.py` regenerates the
LiveArea images (needs Pillow).

## How it works

| Path | What it does |
| ---- | ------------ |
| `source/vita/` | Entry point, vitaGL bindings, touch/buttons, audio output, logging |
| `source/shim/android_shim.c` | Fake `android_app`, looper, input events, asset manager, EGL |
| `source/shim/apk.c` | Reads assets in place from the APK; inflates the library at boot |
| `source/shim/libc_shim.c`, `pthread_shim.c` | bionic layouts (FILE, stat, time_t, 4-byte mutexes…) on top of the local libc |
| `source/shim/opensles_shim.c` | The used slice of OpenSL ES as a software mixer |
| `source/shim/jni_shim.c` | The one Java method the game calls |
| `source/shim/game_hooks.c` | Reads the game's menu/level state and its tappable areas for the controls (the only look inside the game) |
| `source/shim/pointer_gl.c` | Draws the menu pointer over the finished frame |
| `source/shim/dynlib.c` | The import table |
| `third_party/so_util/` | ELF loader for the Vita (MIT, see its LICENSE) |
| `host/` | Test harness |

The game is built for the soft-float calling convention while VitaSDK's
libraries are hard-float, so every import that takes or returns a float goes
through a small wrapper (`SFP` in `source/platform.h`).

## Test harness

`host/` builds the same shims for ARM Linux so the game's library can be run
under `qemu-arm` on a PC:

```sh
make -C host gs_host        # GL calls recorded, nothing drawn
make -C host gs_host_gl     # hard-float like the Vita build, rendered by Mesa

EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 \
GS_SHOTS=/tmp/shots GS_SHOT_EVERY=60 GS_FRAMES=600 GS_INPUT=input.txt \
  qemu-arm host/gs_host_gl game.apk /tmp/gs-data     # or a folder of APKs
```

`GS_INPUT` is a script of `<frame> down|up <id> <x> <y>` and
`<frame> key <button mask>` lines (masks are the `PLAT_BTN_*` values, so buttons
and the pointer can be scripted too); frames
are written as PPM images. See the comment at the top of `host/main.c` for
the other options and `host/Makefile` for the packages each build needs.

## Credits

- TheFloW and Rinnegatamante for so_util and the Vita .so-loader approach
- Rinnegatamante for vitaGL
- bythos14 for kubridge
- Mediocre for the game
