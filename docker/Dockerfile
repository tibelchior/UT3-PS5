# Linux host-build image for UT3 (arm64 native on Apple silicon). Proves the lifted game + Win32/D3D9 host
# layer on a desktop Linux before any PS5 work. Fedora 43, same base as the other ports.
FROM fedora:43
RUN dnf -y install \
        bash coreutils diffutils findutils which file util-linux tar unzip git rsync make patch \
        clang llvm lld gcc gcc-c++ cmake ninja-build pkgconf-pkg-config ccache python3 python3-pip \
        mesa-libEGL-devel mesa-libGLES-devel mesa-libgbm-devel mesa-dri-drivers libglvnd-devel \
        openal-soft-devel zlib-devel libX11-devel \
    && dnf clean all
WORKDIR /work
