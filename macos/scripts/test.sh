#!/usr/bin/env bash
# Extra arguments go to xcodebuild, e.g. -resultBundlePath build/Tests.xcresult (CI uses it).
set -euo pipefail
cd "$(dirname "$0")/.."
xcodegen generate --quiet
xcodebuild -project Waddle.xcodeproj -scheme Waddle -configuration Debug \
  -derivedDataPath build -destination "platform=macOS,arch=$(uname -m)" -quiet test "$@"
