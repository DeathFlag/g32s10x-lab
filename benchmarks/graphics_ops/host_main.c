#if !defined(_WIN32)
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "graphics_ops_bench.h"
#include "image_accel.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#if defined(_WIN32)
#include <windows.h>

static LARGE_INTEGER g_freq;
static LARGE_INTEGER g_start;

static uint32_t host_clock_us(void *user)
{
    LARGE_INTEGER now;
    (void)user;
    QueryPerformanceCounter(&now);
    return (uint32_t)(((now.QuadPart - g_start.QuadPart) * INT64_C(1000000)) / g_freq.QuadPart);
}
#else
#include <time.h>

static uint32_t host_clock_us(void *user)
{
    struct timespec ts;
    (void)user;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * UINT64_C(1000000) +
                      (uint64_t)ts.tv_nsec / UINT64_C(1000));
}
#endif

/* Minimal host stand-ins: the CPU benchmark never opens the V0 accelerator. */
int image_accel_open(void) { return IMAGE_ACCEL_UNAVAILABLE; }
int image_accel_close(void) { return IMAGE_ACCEL_INVALID; }
int image_accel_ready(enum image_accel_engine engine) { (void)engine; return IMAGE_ACCEL_UNAVAILABLE; }
int image_accel_submit(const image_accel_job_t *job, uint32_t *ticket)
{ (void)job; (void)ticket; return IMAGE_ACCEL_UNAVAILABLE; }
int image_accel_poll(uint32_t ticket, image_accel_result_t *result)
{ (void)ticket; (void)result; return IMAGE_ACCEL_UNAVAILABLE; }
int image_accel_discard(uint32_t ticket) { (void)ticket; return IMAGE_ACCEL_UNAVAILABLE; }

static void host_emit(void *user, const graphics_ops_result_t *r)
{
    (void)user;
    printf("%u,%s,%s,%s,%s,%u,%u,%u,%u,%u,%u,%u,%u,%u,%" PRIu32 ",%" PRIu32
           ",%08" PRIx32 ",%d\n",
           r->sample, r->phase, r->case_id, r->op, r->backend, r->width, r->height, r->pitch,
           r->src_pitch, r->x, r->y, r->rect_w, r->rect_h, r->align_bytes, r->effective_bytes,
           r->elapsed_us, r->checksum, r->check_ok);
}

int main(int argc, char **argv)
{
    uint32_t samples = 3;
    if (argc > 1) {
        char *end = NULL;
        const unsigned long v = strtoul(argv[1], &end, 10);
        if (argc != 2 || end == argv[1] || *end || v > 100000UL) {
            fprintf(stderr, "usage: graphics_ops_host [samples]\n");
            return 2;
        }
        samples = (uint32_t)v;
    }
#if defined(_WIN32)
    QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&g_start);
#endif
    puts("sample,phase,case_id,op,backend,width,height,pitch,src_pitch,x,y,rect_w,rect_h,"
         "align_bytes,effective_bytes,elapsed_us,checksum,check_ok");
    return graphics_ops_run(samples, host_clock_us, host_emit, NULL);
}
