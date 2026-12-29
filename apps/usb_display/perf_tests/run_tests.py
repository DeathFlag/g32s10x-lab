"""Exercise the actual C code using host mocks; no device or serial access."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile


def function(source, name):
    import re
    match = re.search(r'^(?:static )?(?:void|bool|error_code_t) ' + name + r'\([^;]*?\)\n\{.*?^\}', source, re.M | re.S)
    if not match:
        raise AssertionError(name)
    return match.group()


def run(sdk):
    app = Path(__file__).resolve().parents[1]
    perf = app / 'usb_display_perf.c'
    display = (app / 'usb_display.c').read_text()
    with tempfile.TemporaryDirectory(prefix='usb-perf-tests-') as temp:
        work = Path(temp)

        def compile_run(name, source, with_perf=False, extra=()):
            src = work / (name + '.c')
            src.write_text(source)
            exe = work / name
            command = ['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-g',
                       '-fsanitize=undefined', '-DUSB_PERF_HOST_TEST',
                       '-I', str(app), '-I', str(app.parents[1] / 'libs/graphics/include'),
                       '-I', str(app.parents[1] / 'ports/soc/g32s10'), str(src)]
            if with_perf:
                command.append(str(perf))
            subprocess.run(command + list(extra) + ['-o', str(exe)], check=True)
            env = dict(os.environ, UBSAN_OPTIONS='halt_on_error=1')
            result = subprocess.run([str(exe)], check=True, text=True, capture_output=True, timeout=10, env=env)
            print(result.stdout.rstrip())
            return result.stdout

        compile_run('rates', (Path(__file__).parent / 'test_perf.c').read_text(), True)

        heap_code = function((sdk / 'code/common/src/newlib_port.c').read_text(), 'newlib_heap_get_info')
        heap_mock = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "newlib_port.h"
static char arena[8192];
#define _user_heap_start arena[0]
#define _user_heap_end arena[4096]
#define _mapped_rtosdata_size 512U
static char *s_newlib_heap_break;
static size_t reusable;
static int locks;
struct mallinfo {size_t fordblks;};
static void __malloc_lock(void *r) {(void)r; ++locks;}
static void __malloc_unlock(void *r) {(void)r; --locks;}
static struct mallinfo mallinfo(void) {assert(locks == 1); return (struct mallinfo){reusable};}
'''
        heap_main = r'''
int main(void) {
    newlib_heap_info_t h;
#ifdef CONFIG_RAMDISK_DEVICE_MAPPED_PRE_LOAD
    const size_t capacity = 3584;
#else
    const size_t capacity = 4096;
#endif
    assert(!newlib_heap_get_info(NULL));
    assert(newlib_heap_get_info(&h) && h.capacity_bytes == capacity);
    assert(h.free_bytes == capacity && h.used_bytes == 0 && locks == 0);
    for (unsigned i=0; i<2000; ++i) {
        size_t committed = (i * 3571U) % capacity;
        reusable = committed / 3;
        s_newlib_heap_break = arena + committed;
        assert(newlib_heap_get_info(&h));
        assert(h.free_bytes == capacity - committed + reusable);
        assert(h.free_bytes + h.used_bytes == capacity);
        assert(h.reusable_bytes + h.uncommitted_bytes == h.free_bytes && locks == 0);
    }
    s_newlib_heap_break = arena + 2048; reusable = 512;
    assert(newlib_heap_get_info(&h) && h.free_bytes == capacity - 1536);
    reusable = 4096;
    assert(!newlib_heap_get_info(&h) && h.free_bytes == 0 && locks == 0);
    s_newlib_heap_break = arena + 5000; reusable = 0;
    assert(!newlib_heap_get_info(&h) && locks == 0);
    puts("PASS heap accounting: initial tail, allocator reuse, invalid bounds, 2000 invariant cases");
}
'''
        for mapped in (False, True):
            compile_run('heap' + str(mapped), heap_mock + heap_code + heap_main,
                        extra=['-I', str(sdk / 'code/include/common')] +
                        (['-DCONFIG_RAMDISK_DEVICE_MAPPED_PRE_LOAD'] if mapped else []))

        # Compile the production JSON formatter, emulating the 256-byte shell
        # buffer. Large counters must still produce a complete parseable line.
        formatter = r'''
#include <assert.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include "usb_display_perf.h"
static struct {unsigned running;} s_ud = {1};
static uint64_t sys_time_get_us(void) {return 9999999999999999999ULL;}
static void im_shell_printf(const char *fmt, ...) {
    char buf[256]; va_list ap; va_start(ap, fmt);
    int n=vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
    assert(n >= 0 && n < (int)sizeof(buf)); fputs(buf, stdout);
}
'''
        formatter_main = r'''
int main(void) {
    usb_perf_heap_t h={true, UINT32_MAX, UINT32_MAX, 0, UINT32_MAX};
    usb_perf_init(0,0);
    for (unsigned i=0; i<UP_COUNTER_COUNT; ++i) usb_perf_add(i, 999999999999999999ULL);
    usb_perf_record(UP_DECODE,999999999999999ULL);
    usb_perf_sample(999999999999999999ULL,0,&h);
    usb_perf_sample_cost(UINT64_MAX);
    usb_display_print_perf();
}
'''
        out = compile_run('json_format', formatter + function(display, 'usb_display_print_perf') + formatter_main, True)
        obj = json.loads(out.split('PERF ', 1)[1])
        assert obj['counters']['payload_bytes'] == 999999999999999999
        assert len(obj['timing_window_us']) == 9
        assert obj['counters']['rx_overlap_packets'] == 999999999999999999
        print('PASS actual firmware JSON: 256-byte per-call limit, large integers, schema')

        integration = (Path(__file__).parent / 'test_pipeline.c.in').read_text()
        functions = '\n'.join(function(display, name) for name in (
            'usb_display_jpeg_is_422', 'usb_display_decode_mjpeg', 'usb_display_present_impl',
            'usb_display_media_frame'))
        compile_run('pipeline', integration.replace('/* PRODUCTION_FUNCTIONS */', functions), True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--sdk-root', type=Path, default=Path(__file__).resolve().parents[1] / 'source')
    run(parser.parse_args().sdk_root)
