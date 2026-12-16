"""Build the production RX and media workers against a pthread USB fixture."""
from pathlib import Path
import re
import subprocess
import tempfile


def run(src):
    source = (src / 'usb_display.c').read_text()
    constants = re.findall(r'^#define USB_DISPLAY_(?:PKT|TYPE|FMT|CMD|BLANK|RECT)[^\n]+',
                           (src / 'usb_display.h').read_text(), re.M)
    types = source[source.index('typedef struct {'):source.index('static struct mutex s_ud_lock;')]
    protocols = source[source.index('static error_code_t usb_display_media_call('):
                       source.index('static bool usb_display_media_frame(')]
    workers = source[source.index('static bool usb_display_media_frame('):
                     source.index('/* ---------- gadget ---------- */')]
    reset = re.search(r'^static void usb_display_reset_assembly\(void\)\n\{.*?^\}', source, re.M | re.S)[0]
    reset += source[source.index('/* Media worker only. RX owns'):source.index('static error_code_t usb_display_recover_scanout')]
    test = (Path(__file__).parent / 'test_latest_frames.c.in').read_text()
    code = (test.replace('/* CONSTANTS */', '\n'.join(constants))
            .replace('/* STATE */', types)
            .replace('/* WORKERS */', reset + '\n' + protocols + workers))
    with tempfile.TemporaryDirectory(prefix='g32_latest_') as directory:
        path = Path(directory)
        harness = path / 'test.c'
        executable = path / 'test'
        harness.write_text(code)
        subprocess.run(['gcc', '-std=c11', '-O1', '-g', '-no-pie', '-Wall', '-Wextra',
                        '-Werror', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                        '-pthread', '-I', str(src), str(harness), '-o', str(executable)], check=True)
        subprocess.run([str(executable)], check=True, timeout=15)


if __name__ == '__main__':
    run(Path(__file__).resolve().parent.parent)
