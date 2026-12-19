#!/usr/bin/env bash
# build.sh <Hyprland commit>: while the image is built (Containerfile), builds and installs Hyprland
# at that commit, and before it the libraries it needs that Arch does not package.
set -euo pipefail
commit=$1

install_cmake() { # source folder, extra cmake options
    cmake -S "$1" -B "$1/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
        -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_TESTING=OFF "${@:2}"
    cmake --build "$1/build" -j"${JOBS:-4}"
    cmake --install "$1/build"
}

mkdir -p /tmp/src && cd /tmp/src
git init -q Hyprland
git -C Hyprland fetch -q --depth 1 https://github.com/hyprwm/Hyprland "$commit"
git -C Hyprland checkout -q FETCH_HEAD
git -C Hyprland submodule update -q --init --recursive --depth 1

# Libraries of Hyprland's development branch that Arch does not package yet.
for lib in hyprtoolkit-lua; do
    grep -q "$lib" Hyprland/CMakeLists.txt || continue
    pkg-config --exists "$lib" && continue
    git clone -q --depth 1 --recurse-submodules "https://github.com/hyprwm/$lib"
    install_cmake "$lib"
done

install_cmake Hyprland -DNO_HYPRPM=ON
Hyprland --version | head -1
