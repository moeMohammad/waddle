#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
./scripts/build.sh
VERSION=$(/usr/libexec/PlistBuddy -c "Print CFBundleShortVersionString" build/Build/Products/Release/Waddle.app/Contents/Info.plist)
STAGE=$(mktemp -d)
ditto build/Build/Products/Release/Waddle.app "$STAGE/Waddle.app"
ln -s /Applications "$STAGE/Applications"
# LICENSE.txt, THIRD_PARTY_NOTICES.md and SOURCE.txt sit next to the app in the disk image.
../packaging/write-notices.sh "$STAGE" macos "$VERSION"
mkdir -p dist
hdiutil create -volname "Waddle $VERSION" -srcfolder "$STAGE" -ov -format UDZO "dist/Waddle-$VERSION.dmg"
echo "Created dist/Waddle-$VERSION.dmg"
