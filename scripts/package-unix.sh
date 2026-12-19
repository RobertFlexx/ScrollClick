#!/bin/sh
# Build and test a release on the target Unix system, then stage a tar archive.
set -eu
cd -- "$(dirname -- "$0")/.."
root=$PWD
build=${1:-build-release}
out=${2:-dist}
if [ "${GITHUB_REF_TYPE:-}" = tag ]; then
    version=${GITHUB_REF_NAME#v}
    case "$version" in ''|*[!0-9A-Za-z.+-]*) echo 'Invalid release version.' >&2; exit 1 ;; esac
    cmake -S . -B "$build" -DCMAKE_BUILD_TYPE=Release -DSCROLLCLICK_BUILD_VERSION="$version"
else
    cmake -S . -B "$build" -DCMAKE_BUILD_TYPE=Release
fi
cmake --build "$build" --parallel "${SCROLLCLICK_JOBS:-4}"
ctest --test-dir "$build" --output-on-failure
version=$("$build/scrollclick" --version | awk '{print $2}')
os=$(uname -s | tr '[:upper:]' '[:lower:]')
if [ "$os" = darwin ]; then os=macos; fi
arch=$(uname -m)
case "$arch" in amd64) arch=x86_64 ;; aarch64) arch=arm64 ;; esac
name="ScrollClick-$version-$os-$arch"
mkdir -p "$out/$name"
out=$(cd "$out" && pwd)
cmake --install "$build" --prefix "$out/$name"
if [ "$os" != macos ]; then
    install -m 0755 "$root/scripts/install.sh" "$out/$name/install.sh"
fi
install -m 0644 "$root/README.md" "$out/$name/README.md"
tar -C "$out" -czf "$out/$name.tar.gz" "$name"
