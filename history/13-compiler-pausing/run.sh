#!/bin/sh
# Builds and runs the demo. Takes the options of `blood build`, such as --dev, --asan or --tsan.
set -e
cd "$(dirname "$0")"
[ -x blood-pausing ] || { echo "Run ./setup.sh first."; exit 1; }
./with-cache.sh build demo.main "${1:---release}" -o ./rel
./rel
