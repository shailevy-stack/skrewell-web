#!/bin/sh
# The app's audio code against the web app's, bit for bit (needs clang and node; runs on macOS and Linux)
set -e
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
clang -std=gnu11 -O2 -ffp-contract=off -Wall -Wextra -Wno-missing-field-initializers -DPLAT_HOST -I../../engine -I../../src -I../Skrewell/Audio -o "$T/host_test" \
  host_test.c ../Skrewell/Audio/skr_host.c ../../engine/skrewell.c ../../engine/skr_bank1.c
node host_test.mjs "$T/host_test" "$T"
