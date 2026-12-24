# Granny Smith for PS Vita

A loader that runs the Android version of *Granny Smith* (Mediocre, 2012) on
the PS Vita. It loads the game's ARMv7 library straight out of your own APK
and gives it a small imitation of the Android NDK to run against: a native
activity and input queue, the asset manager, OpenSL ES, EGL and OpenGL ES 2
(through [vitaGL](https://github.com/Rinnegatamante/vitaGL)).

No game code or data is included. You need your own copy of the game.

## Status

**Not yet run on real hardware.** The same shim code has been exercised on a
PC by running the game's library under `qemu-arm` (see [Test harness](#test-harness)):
it boots, renders the menus and the first level with Mesa's software GLES2,
takes touch and button input, plays audio and writes its save file. What that
cannot cover is everything Vita-specific: vitaGL and its shader translator,
kubridge, the Vita's libc, memory budget and performance. Expect the first
run on a console to need fixes; `ux0:data/grannysmith/log.txt` is written on
every start to help with that.

Tested with *Granny Smith Free* 1.2.0 (`libgrannysmith.so`, armeabi-v7a).

## Installing

1. Install [kubridge](https://github.com/bythos14/kubridge/releases) (`kubridge.skprx`
   under `*KERNEL` in your taiHEN config) and reboot.
2. Make sure `ur0:data/libshacccg.suprx` is present (the shader compiler;
   [ShaRKBR33D](https://github.com/Rinnegatamante/ShaRKBR33D/releases) installs it).
3. Install `GrannySmith.vpk` with VitaShell.
4. Copy your Granny Smith `.apk` into `ux0:data/grannysmith/`. Any file name
   ending in `.apk` works; nothing needs to be unpacked.

## Controls

| Vita               | Game                                          |
| ------------------ | --------------------------------------------- |
| D-pad / left stick | Move the menu pointer                         |
| Cross              | Click under the pointer; jump while playing   |
| Circle / Start     | Back, pause                                   |
| R                  | Jump (right action button)                    |
| L                  | Cane (left action button)                     |
| Square             | Restart the level                             |
| Triangle           | Right item button                             |
| D-pad left / right | Left / right item button while playing        |
| Select             | Android menu key                              |

The game's menus only understand touches, so the d-pad steers a pointer and
Cross taps under it. The pointer is shown in the menus; in a level it comes up
with the pause menu and goes away again once you click or play on. The
touchscreen keeps working as on a phone, and the other buttons press the
game's own on-screen controls.

## Building

With [VitaSDK](https://vitasdk.org) installed (including the `vitaGL`,
`vitaShaRK`, `kubridge` and `mathneon` packages):

```sh
cmake -S . -B build
cmake --build build
```

This produces `build/GrannySmith.vpk`. `tools/make_livearea.py` regenerates the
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
| `source/shim/game_hooks.c` | Reads the game's menu/level state for the controls (the only look inside the game) |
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
  qemu-arm host/gs_host_gl game.apk /tmp/gs-data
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
