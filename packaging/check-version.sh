#!/usr/bin/env bash
# Checks that all three apps carry the same version, and that it matches $1 if given
# (the release workflow passes the tag without its "v"). Prints the version.
set -euo pipefail
cd "$(dirname "$0")/.."

linux=$(grep -oP 'project\(waddle VERSION \K[0-9.]+' CMakeLists.txt)
metainfo=$(grep -oP '<release version="\K[0-9.]+' data/io.github.moeMohammad.Waddle.metainfo.xml | head -1)
macos=$(grep -oP 'MARKETING_VERSION: "\K[0-9.]+' macos/project.yml)
windows=$(grep -oP '<Version>\K[0-9.]+' windows/Directory.Build.props)
want=${1:-$linux}

ok=1
for pair in "CMakeLists.txt:$linux" "metainfo (newest <release>):$metainfo" \
            "macos/project.yml:$macos" "windows/Directory.Build.props:$windows"; do
  if [[ "${pair##*:}" != "$want" ]]; then
    echo "Version mismatch: ${pair%:*} has ${pair##*:}, expected $want" >&2
    ok=0
  fi
done
(( ok )) || { echo "Fix with: ./packaging/set-version.sh $want" >&2; exit 1; }
echo "$want"
