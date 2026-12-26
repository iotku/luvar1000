#!/bin/sh
# Starts a DSP or decoder of our own: tools/new-native.sh dsp|decoder NAME, such as "dsp stereo-width"
set -e
kind=$1 name=$2
case "$kind" in dsp|decoder) ;; *) echo "usage: $0 dsp|decoder NAME" >&2; exit 1;; esac
if ! printf %s "$name" | grep -Eq '^[a-z][a-z0-9-]*$'; then echo "NAME consists of a-z, 0-9 and -" >&2; exit 1; fi
cd "$(dirname "$0")/.."
to=native/$kind/$name
if [ -e "$to" ]; then echo "$to exists already" >&2; exit 1; fi
mkdir -p "$to"
id=$(printf %s "$name" | tr - _)
for f in plugin.cpp test.cpp; do
  sed -e "s/_DSP(template)/_DSP($id)/" -e "s/_DECODER(template)/_DECODER($id)/" -e "s/${kind}_template/${kind}_$id/g" "native/template/$kind/$f" > "$to/$f"
done
echo "Made $to. To build and test only it:"
echo "  cmake -S native -B build-native-$name -DONLY=$name && cmake --build build-native-$name && ctest --test-dir build-native-$name --output-on-failure"
