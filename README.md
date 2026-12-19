# ScrollClick

Turn your mouse wheel into a left-click button. Set the click speed, direction, and number of clicks per notch. Turn it off whenever you want to scroll normally.

## Install

Grab the latest build from [Releases](https://github.com/RobertFlexx/ScrollClick/releases).

### Linux and BSD

Extract the release and run `./install.sh`, or install from source:

```sh
./scripts/install.sh
```

It installs to `~/.local` by default. Use `--prefix /usr/local` for a system-wide install, `--no-deps` to skip dependency installation, or `--x11-only` to build without evdev.

Run `scrollclick` or `~/.local/bin/scrollclick`.

Linux supports Wayland and X11. FreeBSD supports evdev and X11. OpenBSD, NetBSD and DragonFly use X11. With the X11 backend, normal scrolling stays enabled.

### Mouse permissions on Linux

If no mouse is detected, run `scrollclick --diagnose` to check device permissions.

```sh
sudo ./scripts/setup-wheel.sh
```

For an installed copy, the scripts are in `~/.local/share/scrollclick/scripts/`. You can also pass `--setup-wheel` to the installer.

The script grants your account access to wheel mice and uinput through a `scrollclick` group. Log out and back in, or launch it immediately with:

```sh
sg scrollclick -c 'scrollclick'
```

To undo the setup, close ScrollClick and run:

```sh
sudo ./scripts/revert-wheel.sh
```

FreeBSD users need access to evdev and uinput devices for the native backend. Source builds also need `evdev-proto`.

### Windows

Run the setup executable from Releases, or extract the portable ZIP and open `bin/scrollclick-gui.exe`.

To build the installer, open the [MSYS2](https://www.msys2.org/) UCRT64 terminal and run `./scripts/install-windows.sh`.

### macOS

Install `gtk+3` and `pkg-config` with Homebrew, then open `bin/scrollclick` from the release archive or build from source. Grant ScrollClick Accessibility and Input Monitoring permissions.

## Build

Requires C++17, CMake, pkg-config and GTK 3. The evdev backend needs libevdev. The X11 backend needs X11, Xi and XTest.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
./build/scrollclick
```

On Linux and FreeBSD, use `-DSCROLLCLICK_EVDEV=OFF` or `-DSCROLLCLICK_X11=OFF` to build with just one backend.

## Releases

GitHub Actions builds and tests the project. Pushing a version tag publishes Linux, FreeBSD and macOS binaries, a Windows installer and ZIP, source code, and SHA-256 checksums.
