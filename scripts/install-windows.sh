#!/usr/bin/env bash
# Build a Windows installer and portable ZIP from source in MSYS2 UCRT64.
set -euo pipefail
if [[ ${MSYSTEM:-} != UCRT64 ]]; then
    echo 'Install MSYS2 from https://www.msys2.org/ and open its UCRT64 terminal.' >&2
    exit 1
fi
cd -- "$(dirname -- "$0")/.."
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake \
    mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pkgconf \
    mingw-w64-ucrt-x86_64-gtk3 mingw-w64-ucrt-x86_64-librsvg \
    mingw-w64-ucrt-x86_64-nsis zip
cmake -S . -B build-windows -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-windows
ctest --test-dir build-windows --output-on-failure
scripts/package-windows.sh build-windows dist
