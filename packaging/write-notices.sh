#!/usr/bin/env bash
# Writes the license files that must ship with a download into DEST:
#   LICENSE.txt               Waddle's AGPL-3.0
#   THIRD_PARTY_NOTICES.md    what's bundled and under which license
#   SOURCE.txt                where the exact source of this build is
#   licenses/mupdf/           MuPDF's license and its bundled libraries' notices (not on macOS)
#   licenses/*.txt            GPL-3.0 and LGPL-3.0 (Linux, for Qt)
#
#   packaging/write-notices.sh DEST linux|macos VERSION [QT_VERSION]
#
# Windows does the same in windows/scripts/package.ps1. See THIRD_PARTY_NOTICES.md.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
DEST=$1 PLATFORM=$2 VERSION=$3 QT_VERSION=${4:-}
MUPDF_VERSION=${MUPDF_VERSION:-1.26.11}
REPO=https://github.com/moeMohammad/waddle

mkdir -p "$DEST"
cp "$ROOT/LICENSE" "$DEST/LICENSE.txt"
cp "$ROOT/THIRD_PARTY_NOTICES.md" "$DEST/THIRD_PARTY_NOTICES.md"

{
  echo "Waddle $VERSION is free software under the GNU Affero General Public License,"
  echo "version 3 or later (LICENSE.txt). Third-party components: THIRD_PARTY_NOTICES.md."
  echo
  echo "Source code of this build:"
  echo "  $REPO/tree/v$VERSION"
  if [[ "$PLATFORM" != macos ]]; then
    echo
    echo "MuPDF $MUPDF_VERSION source (linked into Waddle), attached to the release:"
    echo "  $REPO/releases/download/v$VERSION/mupdf-$MUPDF_VERSION-source.tar.gz"
    echo "  also at https://mupdf.com/downloads/archive/mupdf-$MUPDF_VERSION-source.tar.gz"
  fi
  if [[ -n "$QT_VERSION" ]]; then
    echo
    echo "Qt $QT_VERSION source (LGPL-3.0, used unmodified):"
    echo "  https://download.qt.io/archive/qt/${QT_VERSION%.*}/$QT_VERSION/single/qt-everywhere-src-$QT_VERSION.tar.xz"
  fi
} > "$DEST/SOURCE.txt"

if [[ "$PLATFORM" != macos ]]; then
  MUPDF="$ROOT/third_party/mupdf"
  mkdir -p "$DEST/licenses/mupdf/thirdparty"
  cp "$MUPDF/COPYING" "$DEST/licenses/mupdf/COPYING"
  for lib in "$MUPDF"/thirdparty/*/; do
    name=$(basename "$lib")
    for f in "$lib"/{LICENSE,LICENSE.TXT,LICENSE.txt,COPYING,COPYRIGHT,NOTICE}; do
      [[ -f "$f" ]] || continue
      mkdir -p "$DEST/licenses/mupdf/thirdparty/$name"
      cp "$f" "$DEST/licenses/mupdf/thirdparty/$name/"
    done
  done
  # libjpeg keeps its license in the README.
  [[ -f "$MUPDF/thirdparty/libjpeg/README" ]] && mkdir -p "$DEST/licenses/mupdf/thirdparty/libjpeg" &&
    cp "$MUPDF/thirdparty/libjpeg/README" "$DEST/licenses/mupdf/thirdparty/libjpeg/README"
fi

if [[ "$PLATFORM" == linux ]]; then
  cp "$ROOT/licenses/GPL-3.0.txt" "$ROOT/licenses/LGPL-3.0.txt" "$DEST/licenses/"
fi
