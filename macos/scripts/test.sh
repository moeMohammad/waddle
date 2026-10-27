#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
xcodegen generate --quiet
xcodebuild -project Waddle.xcodeproj -scheme Waddle -configuration Debug \
  -derivedDataPath build -destination 'platform=macOS,arch=arm64' -quiet test
