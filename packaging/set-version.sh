#!/usr/bin/env bash
# Sets one version number for all three apps, ready for a release:
#   ./packaging/set-version.sh 0.2.0
# Linux:   project(waddle VERSION …) in CMakeLists.txt, plus a <release> in the metainfo
# macOS:   MARKETING_VERSION in macos/project.yml, and CURRENT_PROJECT_VERSION + 1
# Windows: <Version> in windows/Directory.Build.props
# Docs:    "Current version" in docs/shared-spec.md and docs/releasing.md
# The release workflow refuses a tag that doesn't match the four build files. See docs/releasing.md.
set -euo pipefail
cd "$(dirname "$0")/.."

V=${1:-}
[[ "$V" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "usage: $0 MAJOR.MINOR.PATCH" >&2; exit 1; }
METAINFO=data/io.github.moeMohammad.Waddle.metainfo.xml

sed -i -E "s/^project\(waddle VERSION [0-9.]+/project(waddle VERSION $V/" CMakeLists.txt

if ! grep -q "<release version=\"$V\"" "$METAINFO"; then
  sed -i -E "s|^(\s*)<releases>|&\n\1  <release version=\"$V\" date=\"$(date +%F)\"/>|" "$METAINFO"
fi

if ! grep -q "MARKETING_VERSION: \"$V\"" macos/project.yml; then
  sed -i -E "s/(MARKETING_VERSION: \")[0-9.]+/\1$V/" macos/project.yml
  BUILD=$(grep -oP 'CURRENT_PROJECT_VERSION: "\K[0-9]+' macos/project.yml)
  sed -i -E "s/(CURRENT_PROJECT_VERSION: \")[0-9]+/\1$((BUILD + 1))/" macos/project.yml
fi

sed -i -E "s|<Version>[0-9.]+</Version>|<Version>$V</Version>|" windows/Directory.Build.props

sed -i -E "s/^\| Current version \| [0-9.]+ on Linux, macOS and Windows \|/| Current version | $V on Linux, macOS and Windows |/" docs/shared-spec.md

if ! grep -q "^Current version: \*\*$V\*\*" docs/releasing.md; then
  sed -i -E "s/^Current version: \*\*[0-9.]+\*\* \(released [0-9-]+\)/Current version: **$V** (released $(date +%F))/" docs/releasing.md
fi

./packaging/check-version.sh "$V"
