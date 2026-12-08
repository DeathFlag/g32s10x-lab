/* The clock decides how many fixed physics steps a frame runs.
 *
 * Two properties matter and both are easy to get wrong:
 *   - time scale must be linear, or the speed buttons lie;
 *   - a stalled frame must not queue unbounded work, or the loop never recovers.
 */
#include "sandbox_sim.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    sb_clock_t c;

    /* 1x with a 16.6 ms frame and a 4 ms step is about four steps. */
    sb_clock_init(&c, 0.004f, 64);
    unsigned n = sb_clock_advance(&c, 16600, 1);
    assert(n >= 3 && n <= 5);

    /* A wild time scale must be clamped, not honoured. */
    sb_clock_init(&c, 0.004f, 64);
    unsigned big = sb_clock_advance(&c, 16600, 100000);
    assert(big <= 64);

    /* A five second stall is still one frame's worth of work. Without the cap
     * this would ask for 1250 steps. */
    sb_clock_init(&c, 0.004f, 64);
    unsigned stall = sb_clock_advance(&c, 5000000, 1);
    assert(stall <= 64);

    /* The excess is discarded, not carried: the very next ordinary frame must
     * be back to a normal step count rather than draining a backlog. */
    unsigned after = sb_clock_advance(&c, 16600, 1);
    assert(after >= 3 && after <= 5);

    /* Scale is linear over the same wall time. */
    sb_clock_init(&c, 0.004f, 100000);
    unsigned a1 = sb_clock_advance(&c, 400000, 1);
    sb_clock_init(&c, 0.004f, 100000);
    unsigned a4 = sb_clock_advance(&c, 400000, 4);
    assert(a4 >= a1 * 3 && a4 <= a1 * 5);

    /* Elapsed time tracks the scale, so the UI can show how far the sim ran. */
    sb_clock_init(&c, 0.004f, 100000);
    sb_clock_advance(&c, 1000000, 10);
    uint64_t e = sb_elapsed_us(&c);
    assert(e > 9000000ull && e < 11000000ull);

    /* Degenerate input must not divide by zero or spin. */
    sb_clock_init(&c, 0.0f, 64);
    assert(sb_clock_advance(&c, 16600, 1) == 0);
    sb_clock_init(&c, 0.004f, 0);
    assert(sb_clock_advance(&c, 16600, 1) == 0);

    sb_clock_t single;
    sb_clock_init(&single, .004f, 24u);
    sb_clock_step_once(&single);
    assert(sb_elapsed_us(&single) == 4000u);
    puts("PASS time scale is linear and capped");
    return 0;
}
