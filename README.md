# ScrollClick

Convert mouse wheel movement into left clicks. Adjust click duration, release delay, direction, clicks per notch and maximum queued clicks. Toggle the feature off to restore normal mouse operation. The interface also reports converted notches, completed clicks and dropped clicks.

## Install

Download a matching archive or Windows setup executable from [GitHub Releases](https://github.com/RobertFlexx/ScrollClick/releases), or build from source.

| Platform | Backend | Scrolling suppression |
| --- | --- | --- |
| Linux (Wayland and X11) | evdev / uinput | Yes |
| FreeBSD | evdev / uinput | Yes |
| Linux, FreeBSD, OpenBSD, NetBSD, DragonFly (native X11) | XInput2 / XTest | Scroll passes through |
| Windows 10/11 x64 | Low-level mouse hook | Yes |
| macOS | Quartz event tap | Yes |

### Linux and BSD

From a source checkout:

```sh
./scripts/install.sh
```

From an extracted Linux or FreeBSD release archive:

```sh
./install.sh
```

The installer uses `~/.local` by default and installs missing build dependencies through the supported system package manager. Run `scrollclick` or `~/.local/bin/scrollclick` after installation. Options include:

- `--prefix /usr/local` to install system-wide.
- `--no-deps` to use dependencies already installed.
- `--x11-only` for a source build using only XInput2 and XTest.
- `--setup-wheel` to configure Linux evdev permissions during installation.

The Linux source installer supports Debian/Ubuntu, Arch, Fedora/RHEL, openSUSE, AOSC OS, Alpine and Void. Other Linux distributions can use the manual CMake build after installing the dependencies below. FreeBSD and DragonFly use `pkg`, OpenBSD uses `pkg_add`, and NetBSD uses `pkgin`.

FreeBSD's native backend requires readable mouse `/dev/input/event*` nodes and writable `/dev/uinput` or `/dev/input/uinput` according to the system's device permissions. Use `--x11-only` on BSD desktops that use X11 without evdev access. Linux's udev setup is specific to Linux.

### Linux wheel permissions

If ScrollClick reports a permission error or cannot detect a mouse, first run the diagnostic:

```sh
scrollclick --diagnose
```

The diagnostic checks the input directory, wheel capabilities and uinput access without grabbing devices or injecting clicks. A `Permission denied` message means that the kernel device exists but your user cannot open it.

Run the setup from a source checkout:

```sh
sudo ./scripts/setup-wheel.sh
```

Or use the installed script:

```sh
sudo ~/.local/share/scrollclick/scripts/setup-wheel.sh
```

The setup loads uinput if required, creates a dedicated `scrollclick` group, enrolls your desktop user, and installs a udev rule granting that group read access to non-keyboard wheel-mouse interfaces and write access to uinput. The original device owner, group and unrelated ACL entries are retained. uinput access permits synthetic input, so the group is intended for a trusted desktop account.

Sign out and back in to activate the new group. To use it immediately in the existing desktop session, run:

```sh
sg scrollclick -c 'scrollclick --diagnose'
sg scrollclick -c 'scrollclick'
```

When running from the checkout, replace `scrollclick` with `./build/scrollclick` (or the path of your executable). If your session is Wayland, evdev access is required. Automatic mode can fall back to X11 in a native X11 session when evdev cannot start.

To restore the original permissions, first turn ScrollClick off or close it, then run:

```sh
sudo ./scripts/revert-wheel.sh
```

For an installed copy, use `sudo ~/.local/share/scrollclick/scripts/revert-wheel.sh`. This removes the managed rule, module-load configuration, group and group ACLs. Sign out and back in to refresh group membership. Any already loaded uinput module remains available for other applications.

### Windows

Run the `ScrollClick-<version>-windows-x86_64-setup.exe` from Releases for a per-user installation. Launch ScrollClick from the Start menu or desktop shortcut. Remove it through Windows Installed Apps. The portable ZIP can also be extracted and launched using `bin/scrollclick-gui.exe`.

To build the installer yourself, install [MSYS2](https://www.msys2.org/), open the **UCRT64** terminal, and run:

```sh
./scripts/install-windows.sh
```

This produces an NSIS installer and a portable ZIP with GTK runtime libraries in `dist/`. Windows uses a low-level mouse hook and SendInput. If the target application is running with elevated privileges, ScrollClick must run at a compatible privilege level to send clicks to it.

### macOS

Install GTK 3 and pkg-config (for example with Homebrew), then use the CMake instructions below. Enable Accessibility and Input Monitoring for ScrollClick in System Settings. The optional smooth-wheel threshold converts continuous scrolling into notches.

## Build from source

Requirements are a C++17 compiler, CMake 3.16+, pkg-config and GTK 3. Linux and FreeBSD additionally need libevdev for native input. The X11 backend needs X11, XInput2 and XTest development libraries.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/scrollclick
```

Use `-DSCROLLCLICK_EVDEV=OFF` for X11-only builds, or `-DSCROLLCLICK_X11=OFF` for evdev-only builds on Linux and FreeBSD. On Windows, use the MSYS2 UCRT64 terminal. CMake selects the appropriate Windows or macOS backend automatically.

## Using ScrollClick

1. Select **Automatic** or the backend appropriate for your desktop session.
2. Pick a scroll direction, click timing and multiplier. Increase the queue limit if you need to retain more rapid wheel movement.
3. Enable **Scroll to click**. Turn on **Keep normal scrolling** if you also want regular scrolling.
4. Disable the switch or close the window to release input devices and any pending synthetic presses.

The evdev backend reconverts accessible wheel mice, reconnects after unplugging, forwards unrelated mouse events and handles high-resolution wheel reports. On X11, legacy wheel buttons are observed while regular scrolling is preserved.

## Project structure

- `src/core.*` — shared wheel conversion, settings, statistics and click queue.
- `src/engine.*` and `src/wake.hpp` — worker lifecycle, backend selection and interruptible waiting.
- `src/backends/` — Linux/FreeBSD evdev, X11, Windows and macOS implementations.
- `src/main.cpp` — GTK interface and command-line diagnostics.
- `scripts/` — platform installers, package creation and Linux wheel setup/revert.
- `packaging/` — desktop entry and Windows NSIS installer.
- `tests/` — shared input conversion and queue regression tests.

## Releases

The [GitHub Actions workflow](.github/workflows/release.yml) builds and tests Linux (including X11-only), FreeBSD, Windows and macOS. Creating a version tag such as `v1.0.0` triggers packaging and a GitHub release with Linux and FreeBSD archives, a Windows setup executable and portable ZIP, source archive and SHA-256 checksums. Pushes to `main` or `master`, pull requests and manual runs build and test without publishing.

To create local Unix release archives, run `./scripts/package-unix.sh`. To package Windows from an existing UCRT64 build, run `./scripts/package-windows.sh build-windows dist`.
