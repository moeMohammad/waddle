#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
SRC="${1:-shared/waddle.svg}"
OUT=Waddle/Resources/Assets.xcassets/AppIcon.appiconset
mkdir -p "$OUT"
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

cat > "$OUT/Contents.json" <<'JSON'
{
  "images" : [
    { "idiom" : "mac", "size" : "16x16",   "scale" : "1x", "filename" : "icon_16x16.png" },
    { "idiom" : "mac", "size" : "16x16",   "scale" : "2x", "filename" : "icon_16x16@2x.png" },
    { "idiom" : "mac", "size" : "32x32",   "scale" : "1x", "filename" : "icon_32x32.png" },
    { "idiom" : "mac", "size" : "32x32",   "scale" : "2x", "filename" : "icon_32x32@2x.png" },
    { "idiom" : "mac", "size" : "128x128", "scale" : "1x", "filename" : "icon_128x128.png" },
    { "idiom" : "mac", "size" : "128x128", "scale" : "2x", "filename" : "icon_128x128@2x.png" },
    { "idiom" : "mac", "size" : "256x256", "scale" : "1x", "filename" : "icon_256x256.png" },
    { "idiom" : "mac", "size" : "256x256", "scale" : "2x", "filename" : "icon_256x256@2x.png" },
    { "idiom" : "mac", "size" : "512x512", "scale" : "1x", "filename" : "icon_512x512.png" },
    { "idiom" : "mac", "size" : "512x512", "scale" : "2x", "filename" : "icon_512x512@2x.png" }
  ],
  "info" : { "version" : 1, "author" : "xcode" }
}
JSON

cat > Waddle/Resources/Assets.xcassets/Contents.json <<'JSON'
{ "info" : { "version" : 1, "author" : "xcode" } }
JSON
echo "App icon generated in $OUT"
