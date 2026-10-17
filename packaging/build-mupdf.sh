#!/usr/bin/env bash
# Downloads and builds MuPDF as static libraries in third_party/mupdf.
# CMake picks it up automatically, so Waddle needs no MuPDF package at runtime.
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION=${MUPDF_VERSION:-1.26.11}
if [[ -f third_party/mupdf/build/release/libmupdf.a ]]; then
  echo "MuPDF already built in third_party/mupdf"; exit 0
fi
mkdir -p third_party/src
curl -fL "https://mupdf.com/downloads/archive/mupdf-${VERSION}-source.tar.gz" -o "third_party/src/mupdf-${VERSION}.tar.gz"
tar -xzf "third_party/src/mupdf-${VERSION}.tar.gz" -C third_party/src
rm -rf third_party/mupdf
mv "third_party/src/mupdf-${VERSION}-source" third_party/mupdf
make -C third_party/mupdf -j"$(nproc)" HAVE_X11=no HAVE_GLUT=no HAVE_CURL=no USE_TESSERACT=no \
  build=release XCFLAGS=-fPIC libs
echo "MuPDF ${VERSION} built."
