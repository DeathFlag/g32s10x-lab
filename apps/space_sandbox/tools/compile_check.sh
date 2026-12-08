#!/bin/sh
# Standalone syntax/warning check for the portable (non-SDK) modules.
#
# These are the files that build without any SDK headers, which is also the set
# the host regression compiles. Keeping the check here rather than in the CMake
# build means a warning shows up in a second instead of after a full SDK build.
#
# Run it from the app directory or pass that directory as the first argument.
if [ -n "$1" ]; then
    cd "$1" || exit 1
fi
if [ ! -f sandbox_view.c ]; then
    echo "not in the app directory: $(pwd)" >&2
    exit 1
fi

CC=${CC:-cc}
CFLAGS=${CFLAGS:-"-std=c11 -O2 -Wall -Wextra -Wno-unused-parameter -I."}
rc=0

for f in sandbox_view.c sandbox_render.c sandbox_ray.c sandbox_texture.c \
         sandbox_sim.c sandbox_surface.c sandbox_sparks.c sandbox_draw.c sandbox_ui.c \
         sandbox_effects.c sandbox_orbit.c; do
    printf '%-20s ' "$f"
    if out=$($CC $CFLAGS -c "$f" -o /tmp/dsh_$$.o 2>&1); then
        if [ -n "$out" ]; then
            echo "WARN"
            echo "$out"
            rc=1
        else
            echo "ok"
        fi
    else
        echo "FAIL"
        echo "$out"
        rc=1
    fi
done

rm -f /tmp/dsh_$$.o
exit $rc
