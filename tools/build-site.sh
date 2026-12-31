#!/usr/bin/env bash
# The landing page, put together in build-site/ with the pictures of the documentation. .github/workflows/pages.yml publishes it.
# To look at it: python3 -m http.server -d build-site
set -euo pipefail
cd "$(dirname "$0")/.."
rm -rf build-site
mkdir build-site
cp site/* docs/images/* packaging/icon.svg build-site/
# Browsers and caches keep these files for hours, so each address says which version it is
for f in build-site/*; do
  name=${f##*/}
  [ "$name" = index.html ] || perl -pi -e "s/\"\\Q$name\\E\"/\"$name?v=$(git hash-object "$f" | cut -c1-8)\"/g" build-site/index.html
done
