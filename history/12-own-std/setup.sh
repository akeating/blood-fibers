#!/bin/sh
# Makes `std`, a copy of Blood 0.0.25's standard library with the two files from `std-added`.
# Give it a folder with Blood's source, or it downloads that version from GitHub.
set -e
cd "$(dirname "$0")"
[ ! -e std ] || { echo "std exists already. Remove it to start again."; exit 1; }
if [ -n "$1" ]; then source=$1; else
  source=$(mktemp -d)/blood
  git clone --quiet --depth 1 --branch v0.0.25 https://github.com/anomalyco/blood.git "$source"
fi
cp -R "$source/std" std
cp std-added/fiber.blood std/fiber.blood
cp std-added/rt/fiber.blood std/rt/fiber.blood
echo "std is ready. Run: blood test fib"
