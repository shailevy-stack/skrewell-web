#!/bin/sh
# The web app into the app bundle, unchanged but for its font, which comes from the bundle (offline) instead of Google.
# copy-web.sh <repo root> <destination>
set -eu
rm -rf "$2"; mkdir -p "$2"
sed -e '/<link rel="preconnect" href="https:\/\/fonts\./d' \
    -e 's|<link href="https://fonts.googleapis.com/[^>]*>|<link href="fonts/fonts.css" rel="stylesheet">|' "$1/index.html" > "$2/index.html"
if grep -q 'https://fonts\.' "$2/index.html" || ! grep -q 'fonts/fonts.css' "$2/index.html"; then
  echo "error: index.html loads its font in a new way: update ios/scripts/copy-web.sh" >&2; exit 1
fi
cp "$1/manifest.json" "$1"/*.png "$2/"
cp -R "$1/ios/web-extra/fonts" "$2/fonts"
