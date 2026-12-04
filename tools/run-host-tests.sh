#!/bin/sh
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
out=$(mktemp -d)
cleanup()
{
    rm -rf -- "$out"
}
trap cleanup EXIT
cmake -S "$root" -B "$out"
cmake --build "$out"
cmake -E chdir "$out" ctest --output-on-failure
