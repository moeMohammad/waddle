#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
xcodegen generate --quiet
xcodebuild -project Waddle.xcodeproj -scheme Waddle -configuration Release \
  -derivedDataPath build -destination 'generic/platform=macOS' -quiet build
echo "Built: $(pwd)/build/Build/Products/Release/Waddle.app"
