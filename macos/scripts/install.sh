#!/usr/bin/env bash
# Builds Waddle.app, installs it into /Applications and registers it with Finder.
# A running Waddle is left alone (it may hold unsaved annotations): quit and reopen it
# to get the new build.
set -euo pipefail
cd "$(dirname "$0")/.."
# Only for this Mac's processor. Set WADDLE_ARCHS to install something else.
WADDLE_ARCHS="${WADDLE_ARCHS:-$(uname -m)}" ./scripts/build.sh
APP=build/Build/Products/Release/Waddle.app
rm -rf /Applications/Waddle.app
ditto "$APP" /Applications/Waddle.app
/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister -f /Applications/Waddle.app
echo "Installed to /Applications/Waddle.app"
if pgrep -x Waddle >/dev/null; then
  echo "Waddle is running the old build. Quit it (⌘Q) and reopen it to use the new one."
fi
