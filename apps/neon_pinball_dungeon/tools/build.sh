#!/usr/bin/env bash
set -eu
exec python3 "$(dirname "$0")/../../../tools/lab.py" build neon_pinball_dungeon "$@"
