#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
SRC="${1:-../logo.svg}"
OUT=Waddle/Resources/Assets.xcassets/AppIcon.appiconset
TMP=$(mktemp -d)

# Add Apple's margin: wrap the artwork in a 92% scale around the centre (128×128 viewBox).
sed 's|<svg \([^>]*\)>|<svg \1><g transform="translate(64 64) scale(0.92) translate(-64 -64)">|; s|</svg>|</g></svg>|' \
  "$SRC" > "$TMP/mac.svg"

for spec in "16 1" "16 2" "32 1" "32 2" "128 1" "128 2" "256 1" "256 2" "512 1" "512 2"; do
  set -- $spec
  px=$(( $1 * $2 ))
  suffix=""; [ "$2" = 2 ] && suffix="@2x"
  rsvg-convert -w "$px" -h "$px" "$TMP/mac.svg" -o "$OUT/icon_$1x$1$suffix.png"
done

echo "App icon generated in $OUT"
