#!/bin/sh
# Builds the demo and runs one mode of it, such as `./run.sh messages`. Takes an option of `blood build`
# first if you like, such as `./run.sh --tsan messages`.
set -e
cd "$(dirname "$0")"
[ -d std ] || { echo "Run ./setup.sh first."; exit 1; }
how=--release
case "$1" in --*) how=$1; shift ;; esac
../13-compiler-pausing/with-cache.sh build tasks.main "$how" -o ./rel
./rel "$@"
