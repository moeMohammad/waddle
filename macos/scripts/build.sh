#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
xcodegen generate --quiet
# WADDLE_ARCHS=arm64 builds for Apple silicon only. By default Release is universal.
extra=()
[[ -n "${WADDLE_ARCHS:-}" ]] && extra+=("ARCHS=$WADDLE_ARCHS")
xcodebuild -project Waddle.xcodeproj -scheme Waddle -configuration Release \
  -derivedDataPath build -destination 'generic/platform=macOS' -quiet build ${extra[@]+"${extra[@]}"}
echo "Built: $(pwd)/build/Build/Products/Release/Waddle.app"
