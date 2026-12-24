# Test harness builds.  Both run the game's ARM library under qemu-arm.
#
#   gs_host     soft-float, static, GL calls recorded but not drawn
#               needs: gcc-arm-linux-gnueabi qemu-user
#   gs_host_gl  hard-float like the Vita build, renders with Mesa
#               needs: gcc-arm-linux-gnueabihf and the armhf libegl-dev,
#               libgles-dev and libgl1-mesa-dri packages
SHIM := ../source/shim
COMMON := main.c so_host.c \
          $(SHIM)/apk.c $(SHIM)/libc_shim.c $(SHIM)/pthread_shim.c $(SHIM)/android_shim.c \
          $(SHIM)/jni_shim.c $(SHIM)/opensles_shim.c $(SHIM)/gl_shim.c $(SHIM)/game_hooks.c $(SHIM)/games.c $(SHIM)/libc_extra.c $(SHIM)/launcher.c $(SHIM)/dynlib.c $(SHIM)/setjmp.S
HEADERS := $(wildcard *.h $(SHIM)/*.h ../source/*.h)
WARN := -Wall -Wextra -Wno-unused-function -Wno-unused-parameter
ARCH := -marm -march=armv7-a -mfpu=vfpv3-d16

all: gs_host

gs_host: $(COMMON) gl_stub.c $(HEADERS)
	arm-linux-gnueabi-gcc -O1 -g $(ARCH) -mfloat-abi=softfp $(WARN) -D_GNU_SOURCE -o $@ $(COMMON) gl_stub.c \
		-static -pthread -lm -Wl,-z,noexecstack

# GL headers are architecture independent but live next to the build
# machine's own libc headers, so only those three directories are exposed.
glinc:
	mkdir -p glinc
	ln -sfn /usr/include/EGL glinc/EGL
	ln -sfn /usr/include/GLES2 glinc/GLES2
	ln -sfn /usr/include/KHR glinc/KHR

gs_host_gl: $(COMMON) gl_mesa.c $(SHIM)/pointer_gl.c $(HEADERS) | glinc
	arm-linux-gnueabihf-gcc -O1 -g $(ARCH) -mfloat-abi=hard $(WARN) -D_GNU_SOURCE -isystem glinc -o $@ $(COMMON) gl_mesa.c $(SHIM)/pointer_gl.c \
		-L/usr/lib/arm-linux-gnueabihf -Wl,-rpath-link,/usr/lib/arm-linux-gnueabihf -lEGL -lGLESv2 -pthread -lm -Wl,-z,noexecstack

clean:
	rm -rf gs_host gs_host_gl glinc
