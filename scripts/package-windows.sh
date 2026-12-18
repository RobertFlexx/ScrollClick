#!/usr/bin/env bash
# Run in MSYS2 UCRT64 after installing the dependencies listed in install-windows.sh.
set -euo pipefail
shopt -s nullglob
if [[ ${MSYSTEM:-} != UCRT64 ]]; then
    echo 'Run this script in the MSYS2 UCRT64 shell.' >&2
    exit 1
fi
cd -- "$(dirname -- "$0")/.."
root=$PWD
build=${1:-build-windows}
out=${2:-dist}
mkdir -p "$out"
out=$(cd "$out" && pwd)
version=$("$build/scrollclick.exe" --version | awk '{print $2}' | tr -d '\r')
name="ScrollClick-$version-windows-x86_64"
stage=$(mktemp -d "${TMPDIR:-/tmp}/scrollclick-windows.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT
payload="$stage/$name"
mkdir -p "$payload/bin" "$payload/lib" "$payload/share"
cmake --install "$build" --prefix "$(cygpath -m "$payload")"
cp README.md "$payload/README.md"

# Include GTK's runtime data, schemas and image loaders. Keeping bin/lib/share
# together lets the Windows GTK runtime locate its installation directory.
for directory in icons themes glib-2.0/schemas gtk-3.0; do
    if [[ -d $MINGW_PREFIX/share/$directory ]]; then
        mkdir -p "$payload/share/$(dirname "$directory")"
        cp -R "$MINGW_PREFIX/share/$directory" "$payload/share/$directory"
    fi
done
for directory in gdk-pixbuf-2.0 gtk-3.0 gio/modules; do
    if [[ -d $MINGW_PREFIX/lib/$directory ]]; then
        mkdir -p "$payload/lib/$(dirname "$directory")"
        cp -R "$MINGW_PREFIX/lib/$directory" "$payload/lib/$directory"
    fi
done
# Copy only the runtime helper executable and actual loadable libraries.
find "$payload/lib" -type f \( -name '*.a' -o -name '*.la' -o -name '*.pc' \) -delete
cp "$MINGW_PREFIX/bin/gdk-pixbuf-query-loaders.exe" "$payload/bin/"

# Discover PE imports transitively, including modules loaded dynamically by GTK.
# The remaining imports are Windows system libraries.
mapfile -d '' -t queue < <(find "$payload/bin" "$payload/lib" -type f \( -iname '*.exe' -o -iname '*.dll' \) -print0)
for ((i=0; i<${#queue[@]}; i++)); do
    while IFS= read -r dll; do
        [[ -n $dll ]] || continue
        if [[ -f $MINGW_PREFIX/bin/$dll && ! -f $payload/bin/$dll ]]; then
            cp "$MINGW_PREFIX/bin/$dll" "$payload/bin/"
            queue+=("$payload/bin/$dll")
        fi
    done < <(objdump -p "${queue[i]}" | awk '/DLL Name:/ {print $3}' | tr -d '\r')
done

# Query the staged loaders so the relocatable cache refers to this bundle.
"$payload/bin/gdk-pixbuf-query-loaders.exe" --update-cache
# Include upstream dependency license notices supplied by MSYS2 packages.
if [[ -d $MINGW_PREFIX/share/licenses ]]; then
    cp -R "$MINGW_PREFIX/share/licenses" "$payload/share/licenses"
fi

# Confirm that the application loads with the bundled libraries in isolation.
# The toolchain is removed from Windows' DLL search path for this check.
windows_dir=$(cygpath -u "${SYSTEMROOT:-C:/Windows}")
PATH="/usr/bin:$windows_dir/System32:$windows_dir" "$payload/bin/scrollclick.exe" --version
(
    cd "$stage"
    zip -qr "$name.zip" "$name"
    mv "$name.zip" "$out/$name.zip"
)
MSYS2_ARG_CONV_EXCL='*' makensis "/DVERSION=$version" "/DPAYLOAD=$(cygpath -w "$payload")" "/DOUTPUT=$(cygpath -w "$out/$name-setup.exe")" "$(cygpath -w "$root/packaging/windows.nsi")"
printf 'Created %s.zip and %s-setup.exe\n' "$name" "$name"
