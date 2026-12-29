"""Run on the Linux SDK host; mocked hardware, ASan and UBSan."""
from pathlib import Path
import shutil
import subprocess
import tempfile
from test_frame_submit import run as test_submit
from test_reconfigure import run as test_reconfigure
from test_latest_frames import run as test_latest_frames
from test_theme_selection import run as test_theme_selection
from test_audio import run as test_audio
import sys
import argparse

base=Path(__file__).resolve().parent
src=base.parent
import os
sdk=Path(os.environ['IM_SDK_ROOT'])
assets=Path(os.environ['LAB_PRIVATE_ASSETS_ROOT'])/'usb_display'
graphics=src.parents[1]/'libs/graphics/include'
sys.path.insert(0,str(src/"ui"))
from theme_manifest import load_theme,sources as theme_sources,write_config
# Previews are opt-in; normal regression runs leave no generated image folders.
parser=argparse.ArgumentParser();parser.add_argument('--theme');parser.add_argument('--ui-only',action='store_true');parser.add_argument('--previews',action='store_true');args=parser.parse_args()
if args.previews and args.theme not in (None,'endfield','steampunk'):parser.error('Previews are available for endfield and steampunk')
out=base/'previews' if args.previews else None
if out is not None:out.mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(prefix='g32_hub_tests_') as temp:
    tmp=Path(temp)
    headers={
        'im_error.h':'typedef int error_code_t;\n#define IM_OK 0\n#define IM_ERR_UNSUPPORTED -1\n#define IM_ERR_NO_MEMORY -2\n#define IM_ERR_NOT_READY -3\n',
        'im_cache.h':'#include <stddef.h>\n#include <stdint.h>\nvoid *sys_cache_aligned_malloc(uint32_t n);\nvoid sys_cache_free(void *p);\nvoid sys_cache_data_clean_by_addr(const void *,size_t);\n',
        'im_time.h':'#include <stdint.h>\nuint32_t sys_time_get_ms(void);\nuint64_t sys_time_get_us(void);\n',
        'im_log.h':'',
        'im_shell.h':'int im_shell_printf(const char *fmt,...);\n',
        'os/os.h':'void os_enter_critical(void);\nvoid os_exit_critical(void);\n',
        'board_lcd.h':'#include <stdbool.h>\n#include "im_error.h"\nerror_code_t board_lcd_backlight_set(bool on);\n',
        'usb/gadget_display_uac1_hid.h':'#include <stdint.h>\nint gadget_hid_get_connect_status(void);\nint gadget_hid_write(const uint8_t*,unsigned,unsigned,unsigned);\nint gadget_hid_read(uint8_t*,unsigned,unsigned,unsigned);\n',
    }
    for name,text in headers.items():
        p=tmp/name;p.parent.mkdir(parents=True,exist_ok=True);p.write_text(text)
    shutil.copy2(sdk/'code/middleware/fb/include/fb.h',tmp/'fb.h')
    # Non-PIE avoids this VM's libasan/ASLR startup crash (also occurs for empty main).
    common=['gcc','-std=c11','-O1','-g','-no-pie','-Wall','-Wextra','-Werror','-Wno-misleading-indentation',
            '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(src),'-I'+str(graphics),'-I'+str(assets),'-I'+str(assets/'ui/core'),'-I'+str(assets/'ui/themes/handheld_rt')]
    for theme_id in ((args.theme,) if args.theme else ('endfield','template')):
        theme=load_theme(src,theme_id);write_config(src,theme,tmp/'hub_theme_config.h')
        flags=common+['-I'+str(src/'ui/themes'/theme_id)]
        cases=[('ui','test_hub_ui.c'),('nixie','test_nixie.c'),('material','test_material.c'),('hardware','test_hardware.c')] if theme_id=='endfield' else [('contract','test_theme_contract.c')]+([('template_hardware','test_hardware.c')] if theme_id=='template' else [])
        if theme_id=='steampunk':cases += [('steampunk','test_steampunk.c'),('steampunk_hardware','test_hardware.c')]
        if theme_id=='bundle':cases=[('bundle_hardware','test_hardware.c'),('bundle_controls','test_bundle_controls.c')]
        cases += [('music','test_music.c')]
        cases += [('draw','test_draw.c'),('draw_vector','test_draw.c')]
        if theme_id=='endfield':
            cases += [('nixie_vector','test_nixie.c'),('material_vector','test_material.c'),
                      ('endfield','test_endfield.c'),('endfield_vector','test_endfield.c')]
        for name,test_file in cases:
            exe=tmp/name
            production=theme_sources(src,theme)
            if test_file=='test_hardware.c':production.append(src/'usb_display_osd.c')
            if test_file=='test_nixie.c':production=[p for p in production if p.name!='hub_nixie.c']
            extra=['-DHUB_TEST_TEMPLATE=1'] if name in ('template_hardware','steampunk_hardware','bundle_hardware') else []
            if name=='music':extra+=['-DHUB_MUSIC_TEST=1']
            if name in ('steampunk_hardware','bundle_hardware'):extra+=['-DHUB_TEST_STEAMPUNK=1']
            if name=='bundle_hardware':extra+=['-DHUB_BENCH=1']
            if name.endswith('_vector'):extra+=['-DHUB_DRAW_VECTOR_TEST=1']
            subprocess.run(flags+extra+[str(base/test_file)]+[str(p) for p in production]+['-lm','-o',str(exe)],check=True)
            subprocess.run([str(exe)]+([str(out)] if name in ('ui','steampunk') and out is not None else []),check=True,timeout=40)

if args.ui_only:raise SystemExit(0)

test_submit(sdk)
test_reconfigure(src)
test_latest_frames(src)
test_theme_selection(src,sdk)

test_audio(src)
