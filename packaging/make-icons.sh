#!/usr/bin/env bash
# Regenerates the PNG app icons from the master SVG.
# Uses rsvg-convert (librsvg2-tools) if available, else ImageMagick.
set -euo pipefail
cd "$(dirname "$0")/.."
ID=io.github.moeMohammad.Waddle
SVG=data/icons/hicolor/scalable/apps/$ID.svg
for s in 16 24 32 48 64 128 256 512; do
  dir=data/icons/hicolor/${s}x${s}/apps
  mkdir -p "$dir"
  if command -v rsvg-convert >/dev/null; then
    rsvg-convert -w "$s" -h "$s" "$SVG" -o "$dir/$ID.png"
  else
    magick -background none -density $((s * 96 / 128 * 4)) "$SVG" -resize "${s}x${s}" "$dir/$ID.png"
  fi
done
echo "Icons generated."
