#!/bin/sh
# Runs the compiler that adds checks to loops and lets interrupted tasks change threads. It takes the same arguments as `blood`, for example
# ./with-checks.sh build long.main --release -o ./tests/long/rel
# It has a cache of its own: it has the same version number as the installed compiler, so sharing a cache could
# mix up what the two of them compiled.
here=$(cd "$(dirname "$0")" && pwd)
[ -x "$here/blood-fibers" ] || { echo "Run ./setup.sh first."; exit 1; }
BLOOD_CACHE_DIR="${TMPDIR:-/tmp}/blood-fibers-moving-cache"
export BLOOD_CACHE_DIR
mkdir -p "$BLOOD_CACHE_DIR"
exec "$here/blood-fibers" "$@"
