#include "graphics_ops_bench.h"
#include "image_accel.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Host stand-ins: the benchmark uses CPU/reference library paths only. */
int image_accel_open(void) { return IMAGE_ACCEL_UNAVAILABLE; }
int image_accel_close(void) { return IMAGE_ACCEL_INVALID; }
int image_accel_ready(enum image_accel_engine engine) { (void)engine; return IMAGE_ACCEL_UNAVAILABLE; }
int image_accel_submit(const image_accel_job_t *job, uint32_t *ticket)
{ (void)job; (void)ticket; return IMAGE_ACCEL_UNAVAILABLE; }
int image_accel_poll(uint32_t ticket, image_accel_result_t *result)
{ (void)ticket; (void)result; return IMAGE_ACCEL_UNAVAILABLE; }
int image_accel_discard(uint32_t ticket) { (void)ticket; return IMAGE_ACCEL_UNAVAILABLE; }

static uint32_t fake_clock(void *user)
{
    uint32_t *seq = (uint32_t *)user;
    const uint32_t now = *seq;
    *seq += 10U;
    return now;
}

enum { MAX_LINES = 256, MAX_LEN = 512 };
static char g_lines[MAX_LINES][MAX_LEN];
static unsigned g_line_count;
static int g_overflow;

static void capture(void *user, const char *line)
{
    (void)user;
    if (g_line_count >= MAX_LINES || strlen(line) >= MAX_LEN) {
        g_overflow = 1;
        return;
    }
    memcpy(g_lines[g_line_count], line, strlen(line) + 1U);
    ++g_line_count;
}

static int field_count(const char *line)
{
    int commas = 0;
    for (; *line; ++line)
        if (*line == ',')
            ++commas;
    return commas + 1;
}

static const char *field(const char *line, int index, char *buf, size_t cap)
{
    const char *p = line;
    int i = 0;
    while (i < index && *p) {
        if (*p == ',')
            ++i;
        ++p;
    }
    size_t n = 0;
    while (*p && *p != ',' && *p != '\n' && n + 1U < cap)
        buf[n++] = *p++;
    buf[n] = '\0';
    return buf;
}

int main(void)
{
    uint32_t seq = 100U;
    g_line_count = 0;
    g_overflow = 0;
    const int rc = graphics_ops_board_run(1U, fake_clock, capture, &seq);
    if (rc != 0 || g_overflow || g_line_count < 3U) {
        fprintf(stderr, "board smoke failed rc=%d lines=%u overflow=%d\n", rc, g_line_count,
                g_overflow);
        return 1;
    }
    if (strncmp(g_lines[0], "sample,phase,case_id,op,backend,", 32) != 0 ||
        field_count(g_lines[0]) != 18) {
        fprintf(stderr, "board smoke bad header\n");
        return 1;
    }
    unsigned timed = 0, verify = 0;
    char phase[16], elapsed[16], ok[8];
    for (unsigned i = 1; i < g_line_count; ++i) {
        if (field_count(g_lines[i]) != 18) {
            fprintf(stderr, "board smoke bad field count line %u\n", i);
            return 1;
        }
        field(g_lines[i], 1, phase, sizeof(phase));
        field(g_lines[i], 15, elapsed, sizeof(elapsed));
        field(g_lines[i], 17, ok, sizeof(ok));
        if (strcmp(ok, "1") != 0) {
            fprintf(stderr, "board smoke check failed line %u\n", i);
            return 1;
        }
        if (strcmp(phase, "verify") == 0) {
            if (strcmp(elapsed, "0") != 0) {
                fprintf(stderr, "board smoke verify timing not zero\n");
                return 1;
            }
            ++verify;
        } else if (strcmp(phase, "timed") == 0) {
            if (strcmp(elapsed, "10") != 0) {
                fprintf(stderr, "board smoke timed delta wrong: %s\n", elapsed);
                return 1;
            }
            ++timed;
        } else {
            fprintf(stderr, "board smoke unknown phase %s\n", phase);
            return 1;
        }
    }
    if (!timed || timed != verify || (g_line_count - 1U) != 2U * verify) {
        fprintf(stderr, "board smoke line pairing wrong\n");
        return 1;
    }
    printf("PASS board entry: %u verify + %u timed CSV rows, fake clock delta 10us, all checks ok\n",
           verify, timed);
    return 0;
}
