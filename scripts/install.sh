#!/bin/sh
# Build from a source checkout or install a matching prebuilt Unix release.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if [ -f "$here/../CMakeLists.txt" ]; then
    source_dir=$(CDPATH= cd -- "$here/.." && pwd)
    prebuilt=false
elif [ -x "$here/bin/scrollclick" ]; then
    source_dir=$here
    prebuilt=true
else
    echo 'Run this installer from the ScrollClick source or release archive.' >&2
    exit 1
fi
prefix=${HOME}/.local
install_deps=true
setup_wheel=false
x11_only=false
while [ "$#" -gt 0 ]; do
    case "$1" in
        --prefix) [ "$#" -ge 2 ] || exit 2; prefix=$2; shift ;;
        --no-deps) install_deps=false ;;
        --setup-wheel) setup_wheel=true ;;
        --x11-only) x11_only=true ;;
        --help|-h)
            echo "Usage: $0 [--prefix PATH] [--no-deps] [--setup-wheel] [--x11-only]"
            echo 'Default prefix: ~/.local. --x11-only applies to source builds.'
            exit 0 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done
case "$prefix" in /*) ;; *) echo 'Use an absolute installation prefix.' >&2; exit 2 ;; esac
os=$(uname -s)
case "$os" in
    Linux|FreeBSD|OpenBSD|NetBSD|DragonFly) ;;
    *) echo "Use the platform-specific installer on $os." >&2; exit 1 ;;
esac
if [ "$prebuilt" = true ] && [ "$x11_only" = true ]; then
    echo '--x11-only requires a source checkout.' >&2
    exit 2
fi
if [ "$setup_wheel" = true ] && { [ "$os" != Linux ] || [ "$x11_only" = true ]; }; then
    echo '--setup-wheel requires Linux evdev support.' >&2
    exit 2
fi

as_root() {
    if [ "$(id -u)" -eq 0 ]; then
        "$@"
    elif command -v sudo >/dev/null 2>&1; then
        sudo "$@"
    elif command -v doas >/dev/null 2>&1; then
        doas "$@"
    else
        echo 'Run the required system installation with root privileges.' >&2
        return 1
    fi
}

native=false
case "$os" in Linux|FreeBSD) if [ "$x11_only" = false ]; then native=true; fi ;; esac
if [ "$os" = OpenBSD ]; then
    export PKG_CONFIG_PATH="/usr/X11R6/lib/pkgconfig:/usr/local/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
fi
have_dependencies() {
    if [ "$prebuilt" = true ]; then
        # Running --version checks that the executable and its linked libraries load.
        "$source_dir/bin/scrollclick" --version >/dev/null 2>&1
    else
        command -v cmake >/dev/null 2>&1 && command -v c++ >/dev/null 2>&1 &&
            command -v pkg-config >/dev/null 2>&1 && pkg-config --exists gtk+-3.0 x11 xi xtst &&
            { [ "$native" = false ] || pkg-config --exists libevdev; } &&
            { [ "$os" != FreeBSD ] || [ "$native" = false ] ||
              [ -f "$(pkg-config --variable=includedir libevdev)/linux/input.h" ]; }
    fi
}

install_dependencies() {
    case "$os" in
        Linux)
            ID=unknown ID_LIKE=
            [ ! -r /etc/os-release ] || . /etc/os-release
            case " $ID $ID_LIKE " in
                *' aosc '*)
                    as_root apt-get install -y gcc cmake make pkg-config gtk-3 x11-lib libevdev acl kmod ;;
                *' debian '*|*' ubuntu '*)
                    as_root apt-get install -y build-essential cmake pkg-config libgtk-3-dev libx11-dev libxi-dev libxtst-dev libevdev-dev acl kmod ;;
                *' arch '*|*' manjaro '*)
                    as_root pacman -S --needed gcc cmake make pkgconf gtk3 libx11 libxi libxtst libevdev acl kmod ;;
                *' fedora '*|*' rhel '*|*' centos '*)
                    as_root dnf install -y gcc-c++ cmake make pkgconf-pkg-config gtk3-devel libX11-devel libXi-devel libXtst-devel libevdev-devel acl kmod ;;
                *' suse '*|*' opensuse '*|*' opensuse-tumbleweed '*|*' opensuse-leap '*)
                    as_root zypper install -y gcc-c++ cmake make pkg-config gtk3-devel libX11-devel libXi-devel libXtst-devel libevdev-devel acl kmod ;;
                *' alpine '*)
                    as_root apk add build-base cmake pkgconf gtk+3.0-dev libx11-dev libxi-dev libxtst-dev libevdev-dev acl kmod ;;
                *' void '*)
                    as_root xbps-install -Sy base-devel cmake pkg-config gtk+3-devel libX11-devel libXi-devel libXtst-devel libevdev-devel acl kmod ;;
                *) echo 'Install CMake, a C++17 compiler, pkg-config, GTK 3, X11/Xi/XTest and (for evdev) libevdev using your package manager.' >&2; return 1 ;;
            esac ;;
        FreeBSD|DragonFly)
            if [ "$native" = true ]; then
                as_root pkg install -y cmake pkgconf gtk3 libX11 libXi libXtst libevdev evdev-proto
            else
                as_root pkg install -y cmake pkgconf gtk3 libX11 libXi libXtst
            fi ;;
        OpenBSD) as_root pkg_add cmake pkgconf gtk+3 ;;
        NetBSD) as_root pkgin -y install cmake pkgconf gtk3 libX11 libXi libXtst ;;
    esac
}
if ! have_dependencies; then
    if [ "$install_deps" = true ]; then
        install_dependencies
    fi
    if ! have_dependencies; then
        echo 'Required libraries or build tools are missing. For incompatible prebuilt binaries, use the source installer.' >&2
        exit 1
    fi
fi

# Build unprivileged. Elevate only the installation if the prefix requires it.
if [ "$prebuilt" = false ]; then
    build_dir=$(mktemp -d "${TMPDIR:-/tmp}/scrollclick-build.XXXXXXXX")
    trap 'rm -rf "$build_dir"' EXIT HUP INT TERM
    cmake -S "$source_dir" -B "$build_dir" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DSCROLLCLICK_EVDEV="$native"
    cmake --build "$build_dir" --parallel "${SCROLLCLICK_JOBS:-4}"
fi

install_files() {
    if [ "$prebuilt" = false ]; then
        "$@" cmake --install "$build_dir" --prefix "$prefix"
    else
        "$@" install -d "$prefix/bin" "$prefix/share/applications"
        "$@" install -m 0755 "$source_dir/bin/scrollclick" "$prefix/bin/scrollclick"
        "$@" install -m 0644 "$source_dir/share/applications/scrollclick.desktop" "$prefix/share/applications/scrollclick.desktop"
        if [ -d "$source_dir/share/scrollclick/scripts" ]; then
            "$@" install -d "$prefix/share/scrollclick/scripts"
            for script in setup-wheel.sh revert-wheel.sh wheel-access.sh; do
                "$@" install -m 0755 "$source_dir/share/scrollclick/scripts/$script" "$prefix/share/scrollclick/scripts/$script"
            done
        fi
    fi
}
if mkdir -p "$prefix" 2>/dev/null && [ -w "$prefix" ]; then
    install_files
else
    install_files as_root
fi
if [ "$setup_wheel" = true ]; then
    as_root "$prefix/share/scrollclick/scripts/setup-wheel.sh" "${SUDO_USER:-$(id -un)}"
fi
printf 'Installed ScrollClick at %s/bin/scrollclick\n' "$prefix"
if [ "$os" = Linux ] && [ "$native" = true ] && [ "$setup_wheel" = false ]; then
    printf 'To enable evdev access: sudo "%s/share/scrollclick/scripts/setup-wheel.sh"\n' "$prefix"
fi
