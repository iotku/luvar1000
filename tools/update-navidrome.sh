#!/bin/sh
# Brings another version of foo_navidrome into native/components/foo_navidrome/upstream: tools/update-navidrome.sh 1.57.0
# It downloads the tag from GitHub and shows its commit. Look at the difference before you commit it, then follow
# docs/upstream-notes.md. The build of anything downloaded is not started here
set -e
version=${1#v}
if ! printf %s "$version" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+$'; then echo "usage: $0 VERSION, such as 1.57.0" >&2; exit 1; fi
cd "$(dirname "$0")/.."
to=native/components/foo_navidrome/upstream
if [ -n "$(git status --porcelain -- "$to")" ]; then echo "$to has changes that are not committed" >&2; exit 1; fi
from=$(mktemp -d)
trap 'rm -rf "$from"' EXIT
# No hooks and no submodules: nothing of it runs
git -c core.hooksPath=/dev/null -c advice.detachedHead=false clone -q --depth 1 --no-recurse-submodules --branch "v$version" \
  https://github.com/santiagorod92/foo_navidrome.git "$from/navidrome"
commit=$(git -C "$from/navidrome" rev-parse HEAD)
echo "v$version is commit $commit, of $(git -C "$from/navidrome" log -1 --format=%cs)"
echo "Before: $(cat "$to/VERSION"), commit $(cat "$to/COMMIT")"

links=$(cd "$from/navidrome" && find src/core tests LICENSE -type l)
if [ -n "$links" ]; then echo "These are links, which is not expected: $links" >&2; exit 1; fi
head -1 "$from/navidrome/LICENSE" | grep -q 'MIT License' || { echo "The license is another one now" >&2; exit 1; }
rm -rf "$to/src" "$to/tests"
mkdir -p "$to/src"
cp -R "$from/navidrome/src/core" "$to/src/core"
cp -R "$from/navidrome/tests" "$to/tests"
cp "$from/navidrome/LICENSE" "$to/LICENSE"
echo "$version" > "$to/VERSION"
echo "$commit" > "$to/COMMIT"
git --no-pager diff --stat -- "$to" | tail -15
echo "What the parts for Windows and the Mac changed is not here. See docs/upstream-notes.md for what to look at"
