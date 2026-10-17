#!/usr/bin/env bash
# Fallback for machines where the Qt 6 development package is not installed and
# you can't use sudo: unpacks qt6-qtbase-devel (matching the installed Qt) into
# third_party/qt-sysroot and links it to the system's Qt runtime.
# Prefer `sudo dnf install qt6-qtbase-devel` when you can.
# Use with: cmake -B build -DCMAKE_PREFIX_PATH=$PWD/third_party/qt-sysroot/usr
set -euo pipefail
cd "$(dirname "$0")/.."
S=$PWD/third_party/qt-sysroot
VER=$(rpm -q --qf '%{VERSION}-%{RELEASE}' qt6-qtbase)
TMP=$(mktemp -d)
dnf download --destdir "$TMP" "qt6-qtbase-devel-${VER}.$(uname -m)"
rm -rf "$S" && mkdir -p "$S"
(cd "$S" && rpm2cpio "$TMP"/qt6-qtbase-devel-*.rpm | cpio -idm --quiet)
for f in /usr/lib64/libQt6*.so.6*; do
  b=$(basename "$f"); [[ -e "$S/usr/lib64/$b" ]] || ln -s "$f" "$S/usr/lib64/$b"
done
(cd /usr/lib64/qt6 && find . \( -type f -o -type l \)) | while read -r f; do
  t="$S/usr/lib64/qt6/$f"
  [[ -e "$t" ]] || { mkdir -p "$(dirname "$t")"; ln -s "/usr/lib64/qt6/$f" "$t"; }
done
rm -rf "$TMP"
echo "Qt sysroot ready: $S/usr"
