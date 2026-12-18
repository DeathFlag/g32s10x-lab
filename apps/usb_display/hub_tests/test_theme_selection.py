"""Configure/reconfigure the real CMake selection in an isolated host project."""
from pathlib import Path
import json,shutil,subprocess,tempfile,sys

def run(src,sdk):
    sys.path.insert(0,str(src/'ui'))
    from theme_manifest import load_theme,sources
    cmake=sdk/'tools/cmake/linux/cmake-3.28.6-linux-x86_64/bin/cmake'
    with tempfile.TemporaryDirectory(prefix='g32_theme_select_') as directory:
        temp=Path(directory);app=temp/'app/usb_display'
        shutil.copytree(sdk/'code/middleware/graphics/include',temp/'code/middleware/graphics/include')
        shutil.copytree(src,app,ignore=shutil.ignore_patterns('hub_tests','perf_tests','__pycache__'))
        (temp/'CMakeLists.txt').write_text('cmake_minimum_required(VERSION 3.28)\nproject(theme_probe C)\nset(CMAKE_EXPORT_COMPILE_COMMANDS ON)\nset(SDK_FIRMWARE_TARGET theme_probe)\nadd_library(theme_probe STATIC "${CMAKE_CURRENT_SOURCE_DIR}/app/usb_display/hub_ui.c")\ninclude("${CMAKE_CURRENT_SOURCE_DIR}/app/usb_display/ui/theme_build.cmake")\n')
        build=temp/'build'
        def configure(theme,success=True):
            result=subprocess.run([str(cmake),'-S',str(temp),'-B',str(build),'-DHUB_THEME='+theme],capture_output=True,text=True)
            assert (result.returncode==0)==success,result.stdout+result.stderr
        def check(theme):
            data=load_theme(app,theme)
            selected=json.loads((build/'artifacts/hub-theme.json').read_text())
            assert selected['theme']==theme and selected['theme_version']==data['version']
            compiled={Path(c['file']).resolve() for c in json.loads((build/'compile_commands.json').read_text())}
            assert compiled=={p.resolve() for p in sources(app,data)},compiled
            subprocess.run([str(cmake),'--build',str(build),'-j','4'],check=True,stdout=subprocess.DEVNULL)
            symbols=subprocess.check_output(['nm',str(build/'libtheme_probe.a')],text=True)
            assert ('nixie_atlas' in symbols)==('nixie' in data['widgets'])
            assert ('frost_a' in symbols)==('glass' in data['widgets'])
        for theme in ('endfield','template','steampunk','handheld_rt','bundle','endfield'):
            configure(theme);check(theme)
        for invalid in ('unknown_theme','../endfield','endfield;template'):configure(invalid,False)
        manifest=app/'ui/themes/template/theme.json';data=json.loads(manifest.read_text());data['api']=2;manifest.write_text(json.dumps(data))
        configure('template',False)
        try:load_theme(app,'template')
        except ValueError:pass
        else:raise AssertionError('Python reader accepted unsupported API')
        data['api']=1;manifest.write_text(json.dumps(data))
        # A changed source default takes effect after clearing an explicit CMake override.
        (app/'theme_config.json').write_text('{"theme":"template"}\n');configure('');check('template')
    print('Theme selection PASS: bundle and four single themes, no unused widget data, invalid IDs/API rejected, source default')

if __name__=='__main__':
    base=Path(__file__).resolve().parent;run(base.parent,base.parents[2])
