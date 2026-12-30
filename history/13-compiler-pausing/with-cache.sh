#!/bin/sh
# Runs the changed compiler with a cache of its own. It has the same version number as the installed
# one, so sharing a cache could mix up what the two of them compiled.
BLOOD_CACHE_DIR="${TMPDIR:-/tmp}/blood-pausing-cache"
export BLOOD_CACHE_DIR
mkdir -p "$BLOOD_CACHE_DIR"
exec "$(cd "$(dirname "$0")" && pwd)/blood-pausing" "$@"
