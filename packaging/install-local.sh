#!/usr/bin/env bash
# Builds Waddle and installs it for the current user (~/.local), no root needed.
# Extra CMake arguments can be passed via CMAKE_ARGS.
set -euo pipefail
cd "$(dirname "$0")/.."
./packaging/build-mupdf.sh
cmake -B build-release -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$HOME/.local" \
  -DWADDLE_BUILD_TESTS=OFF ${CMAKE_ARGS:-}
cmake --build build-release -j"$(nproc)"
cmake --install build-release
update-desktop-database "$HOME/.local/share/applications"
gtk-update-icon-cache -f -t "$HOME/.local/share/icons/hicolor" 2>/dev/null || true
kbuildsycoca6 2>/dev/null || true          # KDE: refresh the menu / file-association cache
echo
echo "Installed. To make Waddle the default PDF viewer:"
echo "  xdg-mime default io.github.moeMohammad.Waddle.desktop application/pdf"
