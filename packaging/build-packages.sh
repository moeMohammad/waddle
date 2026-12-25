#!/usr/bin/env bash
# Builds the .rpm on this Fedora host, and the .deb inside an Ubuntu distrobox
# named "ubuntu-build" if one exists.
# Extra CMake arguments can be passed via CMAKE_ARGS.
set -euo pipefail
cd "$(dirname "$0")/.."

VERSION=$(grep -oP 'project\(waddle VERSION \K[0-9.]+' CMakeLists.txt)
echo "Building Waddle $VERSION"

./packaging/build-mupdf.sh

# .rpm on the Fedora host
cmake -B build-rpm -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DWADDLE_BUILD_TESTS=OFF ${CMAKE_ARGS:-}
cmake --build build-rpm -j"$(nproc)"
./packaging/write-notices.sh build-rpm/notices linux "$VERSION"
(cd build-rpm && cpack -G RPM)

mkdir -p dist
cp build-rpm/*.rpm dist/

# .deb inside the Ubuntu container (shares your home folder)
if command -v distrobox >/dev/null && distrobox list 2>/dev/null | grep -q ubuntu-build; then
  ./packaging/write-notices.sh build-deb/notices linux "$VERSION"
  distrobox enter ubuntu-build -- env CMAKE_ARGS="${CMAKE_ARGS:-}" bash -c '
    set -e
    cmake -B build-deb -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DWADDLE_BUILD_TESTS=OFF $CMAKE_ARGS
    cmake --build build-deb -j"$(nproc)"
    cd build-deb && cpack -G DEB
  '
  cp build-deb/*.deb dist/
else
  echo "No 'ubuntu-build' distrobox: skipping the .deb"
fi
ls -lh dist/
