cmake_minimum_required(VERSION 3.14)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
  else()
    message(FATAL_ERROR "Please define VITASDK to point to your SDK path!")
  endif()
endif()

project(mediocre_launcher C CXX ASM)
include("${VITASDK}/share/vita.cmake" REQUIRED)

set(VITA_APP_NAME "Mediocre Launcher")
set(VITA_TITLEID "MEDL00001")
set(VITA_VERSION "01.00")
# Extended memory budget.
set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE2=12")

# The build number is the number of commits; the updater compares it with the
# one in the newest release.  UPDATE_REPO is where those releases are.
set(UPDATE_REPO "Swisha33/MediocreLauncherVita" CACHE STRING "GitHub repository the launcher updates from; empty for none")
execute_process(COMMAND git rev-list --count HEAD WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  OUTPUT_VARIABLE BUILD_NUMBER OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT BUILD_NUMBER)
  set(BUILD_NUMBER 0)
endif()
file(WRITE ${CMAKE_BINARY_DIR}/version.txt "${BUILD_NUMBER}\n")
if(UPDATE_REPO)
  set(UPDATE_URL "https://github.com/${UPDATE_REPO}/releases/latest/download/")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wl,-q -O2 -g -Wall -Wextra -Wno-unused-parameter -fno-strict-aliasing -D_GNU_SOURCE")

add_executable(${PROJECT_NAME}
  source/vita/main.c
  source/vita/plat_vita.c
  source/vita/gl_vita.c
  source/vita/update.c
  source/shim/apk.c
  source/shim/libc_shim.c
  source/shim/pthread_shim.c
  source/shim/android_shim.c
  source/shim/jni_shim.c
  source/shim/opensles_shim.c
  source/shim/gl_shim.c
  source/shim/game_hooks.c
  source/shim/games.c
  source/shim/libc_extra.c
  source/shim/launcher.c
  source/shim/pointer_gl.c
  source/shim/dynlib.c
  source/shim/setjmp.S
  third_party/so_util/so_util.c
)

target_include_directories(${PROJECT_NAME} PRIVATE third_party/so_util)
target_compile_definitions(${PROJECT_NAME} PRIVATE BUILD_NUMBER=${BUILD_NUMBER} UPDATE_URL="${UPDATE_URL}")

# so_util is vendored as-is; its warnings are not ours to fix.
set_source_files_properties(third_party/so_util/so_util.c PROPERTIES COMPILE_FLAGS "-w")

target_link_libraries(${PROJECT_NAME}
  curl
  ssl
  crypto
  z
  zstd
  vitaGL
  vitashark
  SceShaccCgExt
  mathneon
  taihen_stub
  SceShaccCg_stub
  kubridge_stub
  stdc++
  pthread
  m
  SceAppMgr_stub
  SceAppUtil_stub
  SceAudio_stub
  SceCommonDialog_stub
  SceCtrl_stub
  SceDisplay_stub
  SceGxm_stub
  SceHttp_stub
  SceNet_stub
  SceNetCtl_stub
  SceSsl_stub
  SceKernelDmacMgr_stub
  ScePower_stub
  SceSysmodule_stub
  SceTouch_stub
  SceVshBridge_stub
)

vita_create_self(eboot.bin ${PROJECT_NAME} UNSAFE)
vita_create_vpk(MediocreLauncher.vpk ${VITA_TITLEID} eboot.bin
  VERSION ${VITA_VERSION}
  NAME ${VITA_APP_NAME}
  FILE sce_sys/icon0.png sce_sys/icon0.png
  FILE sce_sys/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
  FILE sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
  FILE sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
)
