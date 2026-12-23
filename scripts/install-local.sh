#!/bin/bash
# Builds ARMA Files Desktop and installs it for the current user, next to the
# Dolphin of the system (which stays the default file manager).
#
#   scripts/install-local.sh            build and install into ~/.local/arma-files-desktop
#   scripts/install-local.sh --no-dwg   without LibreDWG (DWG drawings then cannot be opened)
#
# Tested on Debian 13 and MX Linux 25 (KDE Plasma 6, KDE Frameworks 6.13).
set -euo pipefail

PREFIX="${PREFIX:-$HOME/.local/arma-files-desktop}"
SOURCE="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${BUILD:-$SOURCE/build}"
LIBREDWG_VERSION="0.15"
LIBREDWG_SHA256="fa24ad4798fcb68ac3432bc6658f037a58d094bde764fa2ca32d86a25266b48d"
WITH_DWG=1
[ "${1:-}" = "--no-dwg" ] && WITH_DWG=0

echo "== Packages needed for building (sudo)"
sudo apt-get build-dep -y dolphin
sudo apt-get install -y ninja-build qt6-pdf-dev qt6-multimedia-dev libmupdf-dev libkf6archive-dev libkf6texteditor-dev kio-extras gettext curl

echo "== Building into $PREFIX"
cmake -S "$SOURCE" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_INSTALL_PREFIX="$PREFIX" -DBUILD_TESTING=OFF
ninja -C "$BUILD"
ninja -C "$BUILD" install

if [ "$WITH_DWG" = 1 ] && [ ! -x "$PREFIX/libexec/libredwg/bin/dwg2dxf" ]; then
    echo "== LibreDWG $LIBREDWG_VERSION (DWG drawings are converted to DXF with it)"
    work="$(mktemp -d)"
    trap 'rm -rf "$work"' EXIT
    curl -fsSL -o "$work/libredwg.tar.xz" \
        "https://github.com/LibreDWG/libredwg/releases/download/$LIBREDWG_VERSION/libredwg-$LIBREDWG_VERSION.tar.xz"
    echo "$LIBREDWG_SHA256  $work/libredwg.tar.xz" | sha256sum -c --quiet -
    tar -xf "$work/libredwg.tar.xz" -C "$work"
    (cd "$work/libredwg-$LIBREDWG_VERSION" \
        && ./configure --prefix="$PREFIX/libexec/libredwg" --disable-bindings --disable-docs >/dev/null \
        && make -j"$(nproc)" >/dev/null && make install >/dev/null)
    rm -f "$PREFIX/libexec/libredwg/lib/libredwg.a"
fi

echo "== Launcher and menu entry"
mkdir -p "$HOME/.local/bin" "$HOME/.local/share/applications"
cat > "$PREFIX/bin/arma-files-desktop" <<LAUNCHER
#!/bin/sh
# Runs ARMA Files Desktop from $PREFIX, next to the Dolphin of the system.
export LD_LIBRARY_PATH="$PREFIX/lib/x86_64-linux-gnu\${LD_LIBRARY_PATH:+:\$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$PREFIX/lib/x86_64-linux-gnu/plugins\${QT_PLUGIN_PATH:+:\$QT_PLUGIN_PATH}"
export XDG_DATA_DIRS="$PREFIX/share:\${XDG_DATA_DIRS:-/usr/local/share:/usr/share}"
exec "$PREFIX/bin/dolphin" "\$@"
LAUNCHER
chmod +x "$PREFIX/bin/arma-files-desktop"
ln -sf "$PREFIX/bin/arma-files-desktop" "$HOME/.local/bin/arma-files-desktop"
# No MimeType line: the Dolphin of the system stays the default for folders.
cat > "$HOME/.local/share/applications/arma-files-desktop.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=ARMA Files Desktop
GenericName=File Manager
GenericName[pl]=Menedżer plików
Comment=File manager with PDF and CAD drawings in tabs
Comment[pl]=Menedżer plików z PDF i rysunkami CAD w kartach
Exec=$PREFIX/bin/arma-files-desktop %u
Icon=system-file-manager
Terminal=false
Categories=Qt;KDE;System;FileTools;FileManager;
DESKTOP
command -v update-desktop-database >/dev/null && update-desktop-database "$HOME/.local/share/applications" || true

echo "== Done: run arma-files-desktop or find ARMA Files Desktop in the menu."
