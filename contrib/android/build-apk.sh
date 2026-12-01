#!/usr/bin/env bash
# Copyright (c) 2026 The Raven Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
#
# Package daemons that have been built for Android as a debug APK.
#
#   contrib/android/build-apk.sh BUILD_DIR...
#
# Each BUILD_DIR is a tree configured with CONFIG_SITE=.../depends/HOST/share/config.site
# for one Android host. JAVA_HOME, ANDROID_HOME (the SDK) and ANDROID_TOOLCHAIN_BIN (for
# llvm-strip) must be set, and gradle must be in the PATH. Arguments after -- go to gradle.
export LC_ALL=C
set -e -o pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
prop() { sed -n "s/^$1=//p" "$here/chain.properties"; }
[ -n "$1" ] || { sed -n '/^#   /s/^# *//p' "$0"; exit 1; }

libs=$here/app/src/main/jniLibs
rm -rf "$libs"
dirs=()
while [ $# -gt 0 ] && [ "$1" != -- ]; do dirs+=("$1"); shift; done
if [ $# -gt 0 ]; then shift; fi

for dir in "${dirs[@]}"; do
  host=$(sed -n 's/^host_alias = //p' "$dir/Makefile")
  case $host in
    aarch64-*) abi=arm64-v8a ;;
    armv7a-*) abi=armeabi-v7a ;;
    x86_64-*) abi=x86_64 ;;
    *) echo "$dir: $host is no Android host" >&2; exit 1 ;;
  esac
  mkdir -p "$libs/$abi"
  "$ANDROID_TOOLCHAIN_BIN/llvm-strip" -o "$libs/$abi/lib$(prop daemon).so" "$dir/src/$(prop daemon)"
  echo "$abi: $(stat -c %s "$libs/$abi/lib$(prop daemon).so") bytes"
done

mkdir -p "$here/app/src/generated/res/drawable-nodpi"
cp "$root/share/pixmaps/$(prop icon)" "$here/app/src/generated/res/drawable-nodpi/icon.png"

version=$(sed -n 's/^define(_CLIENT_VERSION_\(MAJOR\|MINOR\|REVISION\), *\([0-9]*\)).*/\2/p' "$root/configure.ac" | paste -sd.)
cd "$here"
gradle --no-daemon -PnodeVersion="$version" assembleDebug "$@"
ls -l "$here"/app/build/outputs/apk/debug/*.apk
