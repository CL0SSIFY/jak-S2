# docker/Switch2.Dockerfile -- Switch 2 build image (AI-assisted)
#
# devkitPro's devkitA64 + the ouncebrew Switch 2 devkit (libounce, OunceVK, libkaihen from
# pkg.ouncebrew.org) + drako3d and its tools built from source:
#   drakotools (drakodef/drakomme) -> drako3d (libdrako3d.a into $DEVKITPRO/libounce)
#   uam2 (GLSL -> Switch 2 .dksh, Mesa NAK backend) -> $DEVKITPRO/tools/bin/uam2
#
#   docker build -f docker/Switch2.Dockerfile -t jak-switch2 docker
#   docker run --rm -v "$PWD:/src" -w /src jak-switch2 env SWITCH2=1 scripts/build-switch.sh
#
# Every ouncebrew repo is pinned to a commit so the image is reproducible.
FROM docker.io/devkitpro/devkita64:20260219

ARG OUNCE_DEVKIT_REV=5e957599bd498643d82e5470aec80da67a12685d
ARG DRAKOTOOLS_REV=b32fe6e43533e80414f6aa4ad3b899ed077f806c
ARG DRAKO3D_REV=d1f05077667d0eabdd39d8a65483ffcec51807c2
ARG UAM2_REV=7db77e720184d7de389f4fd5c0dd761f7b8b8f90

# Host build deps. Debian 12's meson (1.0) and rustc (1.63) are too old for uam2/Mesa 26.3,
# so meson comes from pip and Rust from rustup below.
RUN apt-get update && apt-get install -y --no-install-recommends \
        git curl ca-certificates build-essential pkg-config ninja-build cmake \
        python3 python3-pip python3-venv flex bison \
        spirv-tools libzstd-dev zlib1g-dev libdrm-dev libexpat1-dev libclang-dev \
    && rm -rf /var/lib/apt/lists/*

RUN python3 -m venv /opt/pyenv && /opt/pyenv/bin/pip install --no-cache-dir \
        "meson>=1.7" mako pyyaml packaging
ENV PATH=/opt/pyenv/bin:/root/.cargo/bin:${PATH}

RUN curl -fsSL https://sh.rustup.rs | sh -s -- -y --profile minimal \
    && cargo install --locked bindgen-cli cbindgen \
    && rm -rf /root/.cargo/registry /root/.cargo/git

# ounce devkit: libounce, ouncevk, libkaihen from the [ounce] pacman repo.
RUN git clone https://github.com/ouncebrew/ounce-devkit /tmp/ounce-devkit \
    && git -C /tmp/ounce-devkit checkout ${OUNCE_DEVKIT_REV} \
    && sh /tmp/ounce-devkit/install.sh && rm -rf /tmp/ounce-devkit

# drakotools -> drakodef / drakomme on PATH (drako3d's Makefile runs them).
RUN git clone https://github.com/ouncebrew/drakotools /tmp/drakotools \
    && git -C /tmp/drakotools checkout ${DRAKOTOOLS_REV} \
    && meson setup /tmp/drakotools/build /tmp/drakotools --prefix=${DEVKITPRO}/tools \
    && ninja -C /tmp/drakotools/build install && rm -rf /tmp/drakotools
ENV PATH=${DEVKITPRO}/tools/bin:${PATH}

# drako3d for Switch 2 (GPU_ARCH=ampere, the default) -> $DEVKITPRO/libounce.
RUN git clone https://github.com/ouncebrew/drako3d /tmp/drako3d \
    && git -C /tmp/drako3d checkout ${DRAKO3D_REV} \
    && make -C /tmp/drako3d -j"$(nproc)" install && rm -rf /tmp/drako3d

# uam2 (downloads Mesa 26.3 as a meson subproject).
RUN git clone https://github.com/ouncebrew/uam2 /tmp/uam2 \
    && git -C /tmp/uam2 checkout ${UAM2_REV} \
    && meson setup /tmp/uam2/build /tmp/uam2 \
    && ninja -C /tmp/uam2/build \
    && install -m755 /tmp/uam2/build/source/uam2 ${DEVKITPRO}/tools/bin/uam2 \
    && rm -rf /tmp/uam2

RUN uam2 --version && ls ${DEVKITPRO}/libounce/lib/libdrako3d.a ${DEVKITPRO}/libounce/include/drako3d.h
