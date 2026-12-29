#!/bin/bash
set -euo pipefail
tests=$(cd "$(dirname "$0")" && pwd)
if (( $# == 0 )); then set -- "$(cd "$tests/../.." && pwd)"; fi
d=$(mktemp -d)
trap 'rm -rf -- "$d"' EXIT
mkdir "$d/os"
touch "$d"/{board_msc.h,im_msc_device.h,im_shell.h,os/os.h}
for root in "$@"; do
    a="$root/apps/mountain"
    "${CC:-gcc}" -D_DEFAULT_SOURCE -std=c11 -O2 -Wall -Werror -Wextra -I"$d" -I"$a" \
      -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie \
      "$tests/mountain.c" "$a"/mountain_{ray_kernel,rays,sim}.c -lm -o "$d/check"
    (cd "$d" && ./check) | tee "$d/latest"
    if [[ -f $d/first ]]; then cmp "$d/latest" "$d/first"; else cp "$d/latest" "$d/first"; fi
done
