#!/usr/bin/env bash
# Build the OpenGOAL runtime as a Nintendo Switch NRO.
# SWITCH_GAME (default jak1) bakes in which game the NRO boots -- pass jak2 for Jak II, or
# "all" for one launcher NRO that asks at startup (package with package-switch-launcher.sh).
# Each game must be packaged into its own sdmc:/switch/<game>/ folder (package-switch.sh).
# SWITCH2=1 builds for Switch 2 (libounce + drako3d, no OpenGL; image: docker/Switch2.Dockerfile).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SWITCH2="${SWITCH2:-0}"
if [[ "${SWITCH2}" == "1" ]]; then
  BUILD_DIR="${BUILD_DIR:-${ROOT}/build-switch2}"
  TOOLCHAIN="${ROOT}/cmake/toolchains/Switch2.cmake"
else
  BUILD_DIR="${BUILD_DIR:-${ROOT}/build-switch}"
  TOOLCHAIN="${ROOT}/cmake/toolchains/Switch.cmake"
fi
SWITCH_GAME="${SWITCH_GAME:-jak1}"
DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
GENERATOR="${CMAKE_GENERATOR:-Ninja}"

if [[ ! -x "${DEVKITPRO}/devkitA64/bin/aarch64-none-elf-g++" && \
      ! -x "${DEVKITPRO}/devkitA64/bin/aarch64-none-elf-g++.exe" ]]; then
  echo "error: devkitA64 was not found under DEVKITPRO=${DEVKITPRO}" >&2
  echo "Install the devkitPro switch-dev group and set DEVKITPRO if it is not /opt/devkitpro." >&2
  exit 1
fi

if [[ "${SWITCH2}" == "1" ]]; then
  for f in libounce/lib/libnx.a libounce/lib/libdrako3d.a portlibs/switch2/lib/kaihen-jit.o \
           portlibs/switch/lib/libSDL2.a tools/bin/uam2; do
    if [[ ! -e "${DEVKITPRO}/${f}" ]]; then
      echo "error: missing ${DEVKITPRO}/${f}" >&2
      echo "Use the Switch 2 image: docker build -f docker/Switch2.Dockerfile -t jak-switch2 docker" >&2
      exit 1
    fi
  done
else
  for lib in libSDL2.a libEGL.a libglapi.a libdrm_nouveau.a; do
    if [[ ! -f "${DEVKITPRO}/portlibs/switch/lib/${lib}" ]]; then
      echo "error: missing ${DEVKITPRO}/portlibs/switch/lib/${lib}" >&2
      echo "Install the devkitPro Switch SDL2/Mesa portlibs (switch-sdl2 and switch-mesa)." >&2
      exit 1
    fi
  done
fi

cmake -S "${ROOT}" -B "${BUILD_DIR}" -G "${GENERATOR}" \
  -DCMAKE_TOOLCHAIN_FILE="${TOOLCHAIN}" \
  -DDEVKITPRO="${DEVKITPRO}" \
  -DCMAKE_BUILD_TYPE=Release \
  -DSTATICALLY_LINK=ON \
  -DBUILD_TESTING=OFF \
  -DSWITCH_GAME="${SWITCH_GAME}" \
  -DSWITCH2_DK_DEBUG="${SWITCH2_DK_DEBUG:-OFF}"

cmake --build "${BUILD_DIR}" --target gk_nro --parallel "${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"

echo "Built ${BUILD_DIR}/game/gk.nro (game: ${SWITCH_GAME})"
