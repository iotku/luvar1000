#!/usr/bin/env bash
# Builds QuickJS, the engine of scripted panels, for systems whose own is older than 2025, such as Ubuntu 24.04.
# usage: tools/build-quickjs.sh FOLDER, then cmake -DCMAKE_PREFIX_PATH=FOLDER ...
# The Flatpak uses the same version, see packaging/flatpak.
set -euo pipefail

[[ $# = 1 ]] || { echo "usage: $0 FOLDER" >&2; exit 1; }
mkdir -p "$1"
to=$(cd "$1" && pwd)
name=quickjs-2026-06-04
sum=b376e839b322978313d929fd20663b11ba58b75df5a46c126dd19ea2fa70ad2a

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
curl -fsSL --retry 3 -o "$work/$name.tar.xz" "https://bellard.org/quickjs/$name.tar.xz"
echo "$sum  $work/$name.tar.xz" | sha256sum -c --quiet
tar -xf "$work/$name.tar.xz" -C "$work"
jobs=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)
make -j"$jobs" -C "$work/$name" libquickjs.a > /dev/null
install -Dm644 "$work/$name/libquickjs.a" "$to/lib/quickjs/libquickjs.a"
install -Dm644 -t "$to/include/quickjs" "$work/$name/quickjs.h" "$work/$name/quickjs-libc.h"
install -Dm644 "$work/$name/LICENSE" "$to/share/licenses/quickjs/LICENSE"
echo "QuickJS is in $to"
