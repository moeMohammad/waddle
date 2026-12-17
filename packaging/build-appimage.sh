#!/usr/bin/env bash
# Builds a portable AppImage in dist/: Waddle-<version>-x86_64.AppImage.
# Bundles Qt (with the Wayland and X11 platform plugins) and links MuPDF statically.
#
# Qt comes from qmake: set QMAKE, or have qmake6/qmake on PATH. Without either,
# it falls back to the rootless sysroot from packaging/qt-sysroot.sh.
# The release workflow (.github/workflows/release.yml) runs this on Ubuntu 22.04,
# so the AppImage runs on distributions with glibc 2.35 or newer.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT=$(pwd)

VERSION=$(grep -oP 'project\(waddle VERSION \K[0-9.]+' CMakeLists.txt)
APP_ID=io.github.moeMohammad.Waddle
BUILD=build-appimage
APPDIR="$ROOT/$BUILD/AppDir"
TOOLS="$ROOT/third_party/appimage-tools"
OUT="$ROOT/dist/Waddle-$VERSION-x86_64.AppImage"

if [[ -z "${QMAKE:-}" ]]; then
  QMAKE=$(command -v qmake6 || command -v qmake || true)
  [[ -z "$QMAKE" && -x third_party/qt-sysroot/usr/lib64/qt6/bin/qmake ]] && QMAKE="$ROOT/third_party/qt-sysroot/usr/lib64/qt6/bin/qmake"
fi
[[ -x "$QMAKE" ]] || { echo "qmake not found: set QMAKE or put Qt's bin folder on PATH" >&2; exit 1; }
export QMAKE
QT_PLUGINS=$("$QMAKE" -query QT_INSTALL_PLUGINS)
echo "Building Waddle $VERSION AppImage with $("$QMAKE" -query QT_VERSION) from $QT_PLUGINS"

./packaging/build-mupdf.sh

# 1. Build and install into the AppDir
cmake -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DWADDLE_BUILD_TESTS=OFF ${CMAKE_ARGS:-}
cmake --build "$BUILD" -j"$(nproc)"
rm -rf "$APPDIR"
DESTDIR="$APPDIR" cmake --install "$BUILD"

# The installed .desktop file runs /usr/bin/waddle by absolute path. Inside an
# AppImage the binary lives elsewhere, so call it by name.
DESKTOP="$APPDIR/usr/share/applications/$APP_ID.desktop"
sed -i -e 's|^Exec=/usr/bin/waddle|Exec=waddle|' -e 's|^TryExec=.*|TryExec=waddle|' "$DESKTOP"

# 2. Fetch linuxdeploy and its Qt plugin (once; third_party/ is gitignored)
mkdir -p "$TOOLS"
for tool in linuxdeploy linuxdeploy-plugin-qt; do
  if [[ ! -x "$TOOLS/$tool-x86_64.AppImage" ]]; then
    curl -fL "https://github.com/linuxdeploy/$tool/releases/download/continuous/$tool-x86_64.AppImage" \
      -o "$TOOLS/$tool-x86_64.AppImage"
    chmod +x "$TOOLS/$tool-x86_64.AppImage"
  fi
done
export PATH="$TOOLS:$PATH"
export APPIMAGE_EXTRACT_AND_RUN=1   # no FUSE needed (CI runners and containers)
# linuxdeploy's bundled strip can't read newer binaries (Fedora's .relr.dyn sections),
# and Qt ships stripped anyway.
export NO_STRIP=1

# 3. Bundle Qt. linuxdeploy-plugin-qt always adds the X11 plugin; add Wayland too,
# because Waddle is Wayland-native. The plugin's file name changed across Qt 6
# releases (libqwayland-egl.so + libqwayland-generic.so, later libqwayland.so).
WAYLAND=$(cd "$QT_PLUGINS/platforms" && ls libqwayland*.so 2>/dev/null | paste -sd';' || true)
[[ -n "$WAYLAND" ]] || { echo "No Qt Wayland platform plugin in $QT_PLUGINS/platforms" >&2; exit 1; }
export EXTRA_PLATFORM_PLUGINS="$WAYLAND"
# xdgdesktopportal gives native file dialogs through the desktop portal.
[[ -f "$QT_PLUGINS/platformthemes/libqxdgdesktopportal.so" ]] && export EXTRA_QT_PLUGINS="platformthemes/libqxdgdesktopportal.so"

linuxdeploy-x86_64.AppImage --appdir "$APPDIR" \
  --executable "$APPDIR/usr/bin/waddle" \
  --desktop-file "$DESKTOP" \
  --icon-file "$APPDIR/usr/share/icons/hicolor/256x256/apps/$APP_ID.png" \
  --plugin qt

# The Wayland platform plugin needs its shell and graphics integrations at runtime,
# and some plugin-qt versions skip them. Copy any that are missing and bundle their libraries.
extra=()
for dir in wayland-shell-integration wayland-decoration-client wayland-graphics-integration-client; do
  if [[ -d "$QT_PLUGINS/$dir" && ! -d "$APPDIR/usr/plugins/$dir" ]]; then
    mkdir -p "$APPDIR/usr/plugins/$dir"
    cp -L "$QT_PLUGINS/$dir"/*.so "$APPDIR/usr/plugins/$dir/"
    extra+=(--deploy-deps-only "$APPDIR/usr/plugins/$dir")
  fi
done
(( ${#extra[@]} )) && linuxdeploy-x86_64.AppImage --appdir "$APPDIR" "${extra[@]}"

# 4. License files: Waddle, MuPDF and Qt, plus the package copyright file of every
# other bundled library (Debian/Ubuntu /usr/share/doc/<pkg>/copyright, or Fedora's
# /usr/share/licenses/<pkg>). Libraries from Qt's own binaries have no package; THIRD_PARTY_NOTICES covers them.
NOTICES="$APPDIR/usr/share/doc/waddle"
rm -rf "$NOTICES"
./packaging/write-notices.sh "$NOTICES" linux "$VERSION" "$("$QMAKE" -query QT_VERSION)"
mkdir -p "$NOTICES/licenses/system"
for lib in "$APPDIR"/usr/lib/*.so*; do
  name=$(basename "$lib")
  src=$(ls {/usr/lib/x86_64-linux-gnu,/lib/x86_64-linux-gnu,/usr/lib64,/usr/lib}/"$name" 2>/dev/null | head -1 || true)
  [[ -n "$src" ]] || continue
  if command -v dpkg >/dev/null; then
    pkg=$( (dpkg -S "$src" || dpkg -S "$(readlink -f "$src")") 2>/dev/null | head -1 | cut -d: -f1 || true)
    [[ -n "$pkg" && -f "/usr/share/doc/$pkg/copyright" ]] && cp "/usr/share/doc/$pkg/copyright" "$NOTICES/licenses/system/$pkg.copyright"
  elif command -v rpm >/dev/null; then
    pkg=$(rpm -qf --qf '%{NAME}\n' "$src" 2>/dev/null | head -1 || true)
    if [[ -n "$pkg" && -d "/usr/share/licenses/$pkg" ]]; then
      mkdir -p "$NOTICES/licenses/system/$pkg"
      cp -r "/usr/share/licenses/$pkg"/. "$NOTICES/licenses/system/$pkg/"
    fi
  fi
done
echo "Bundled licenses: $(find "$NOTICES/licenses/system" -mindepth 1 -maxdepth 1 | wc -l) system packages"

# 5. Pack
mkdir -p dist
rm -f "$OUT"
LDAI_OUTPUT="$OUT" linuxdeploy-x86_64.AppImage --appdir "$APPDIR" --output appimage
echo "Created $OUT"
