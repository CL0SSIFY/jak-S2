# cmake/toolchains/Switch2.cmake -- Nintendo Switch 2 build (libounce + drako3d).
#
# Same shape as Switch.cmake, but against the ouncebrew Switch 2 devkit
# (https://github.com/ouncebrew/ounce-devkit): libounce is a libnx fork installed in
# $DEVKITPRO/libounce, drako3d (deko3d API, Ampere backend) installs into the same
# folder, and shaders compile with uam2. The renderer is drako3d only: no Mesa/EGL,
# no OpenGL fallback (NINTENDO_SWITCH2 / __SWITCH2__ gate that).
#
# Everything else in the tree keys off NINTENDO_SWITCH / __SWITCH__ exactly as on Switch 1.

if(NOT DEFINED DEVKITPRO)
  if(DEFINED ENV{DEVKITPRO})
    set(DEVKITPRO "$ENV{DEVKITPRO}")
  else()
    message(FATAL_ERROR "Pass -DDEVKITPRO=/opt/devkitpro (env var DEVKITPRO is not visible here)")
  endif()
endif()
string(REPLACE "\\" "/" DEVKITPRO "${DEVKITPRO}")
set(DEVKITA64 "${DEVKITPRO}/devkitA64")
set(LIBOUNCE "${DEVKITPRO}/libounce")

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

if(CMAKE_HOST_WIN32)
  set(SWITCH_HOST_EXE_SUFFIX ".exe")
else()
  set(SWITCH_HOST_EXE_SUFFIX "")
endif()

set(SWITCH_TOOLCHAIN_BIN "${DEVKITA64}/bin")
set(CMAKE_C_COMPILER   "${SWITCH_TOOLCHAIN_BIN}/aarch64-none-elf-gcc${SWITCH_HOST_EXE_SUFFIX}")
set(CMAKE_CXX_COMPILER "${SWITCH_TOOLCHAIN_BIN}/aarch64-none-elf-g++${SWITCH_HOST_EXE_SUFFIX}")
set(CMAKE_ASM_COMPILER "${SWITCH_TOOLCHAIN_BIN}/aarch64-none-elf-gcc${SWITCH_HOST_EXE_SUFFIX}")
set(CMAKE_AR           "${SWITCH_TOOLCHAIN_BIN}/aarch64-none-elf-gcc-ar${SWITCH_HOST_EXE_SUFFIX}")
set(CMAKE_RANLIB       "${SWITCH_TOOLCHAIN_BIN}/aarch64-none-elf-gcc-ranlib${SWITCH_HOST_EXE_SUFFIX}")

# Cortex-A78C, from libounce's switch2_cpu.mk (SWITCH2_CPU).
set(SWITCH_ARCH_FLAGS "-mcpu=cortex-a78c+crypto -mtp=soft -fPIE -fsigned-char")
set(CMAKE_C_FLAGS_INIT   "${SWITCH_ARCH_FLAGS} -D__SWITCH__ -D__SWITCH2__ -D__BYTE_ORDER=1234")
set(CMAKE_CXX_FLAGS_INIT "${SWITCH_ARCH_FLAGS} -D__SWITCH__ -D__SWITCH2__ -D__BYTE_ORDER=1234")
set(CMAKE_ASM_FLAGS_INIT "${SWITCH_ARCH_FLAGS}")

set(CMAKE_EXE_LINKER_FLAGS_INIT
    "-specs=${LIBOUNCE}/switch.specs ${SWITCH_ARCH_FLAGS} -L${LIBOUNCE}/lib -L${DEVKITPRO}/portlibs/switch2/lib -L${DEVKITPRO}/portlibs/switch/lib")

# portlibs/switch2 first (Switch 2 builds of portlibs), then devkitPro's Switch portlibs,
# which the ounce devkit says work unchanged when they only use libc + libnx (SDL2).
set(CMAKE_FIND_ROOT_PATH "${DEVKITA64}/aarch64-none-elf" "${LIBOUNCE}"
    "${DEVKITPRO}/portlibs/switch2" "${DEVKITPRO}/portlibs/switch")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

include_directories(SYSTEM "${LIBOUNCE}/include" "${DEVKITPRO}/portlibs/switch2/include"
                    "${DEVKITPRO}/portlibs/switch/include")
link_directories("${LIBOUNCE}/lib" "${DEVKITPRO}/portlibs/switch2/lib" "${DEVKITPRO}/portlibs/switch/lib")

# uam2 = drako3d's shader compiler (same CLI/GLSL rules/.dksh output as uam).
set(DK_UAM_EXE "${DEVKITPRO}/tools/bin/uam2" CACHE FILEPATH "deko3d/drako3d shader compiler")

set(NINTENDO_SWITCH TRUE)
set(NINTENDO_SWITCH2 TRUE)
