"""Configure/reconfigure the real CMake selection in an isolated host project."""
from pathlib import Path
import os,hashlib,json,shutil,subprocess,tempfile,sys

def run(src,sdk):
    sys.path.insert(0,str(src/'ui'))
    from theme_manifest import build_inputs,load_theme,sources
    cmake=sdk/'tools/cmake/linux/cmake-3.28.6-linux-x86_64/bin/cmake'
    with tempfile.TemporaryDirectory(prefix='g32_theme_select_') as directory:
        temp=Path(directory);app=temp/'apps/usb_display'
        graphics=src.parents[1]/'libs/graphics/include'
        assets=Path(os.environ['LAB_PRIVATE_ASSETS_ROOT'])/'usb_display'
        shutil.copytree(src,app,ignore=shutil.ignore_patterns('hub_tests','perf_tests','__pycache__'))
        layout=app/'ui/themes/steampunk/assets/steam_layout.inc'
        scratch=layout.with_name('local.inc')
        scratch.write_bytes(b'not a build input')
        inputs={}
        for name in ('bundle','steampunk','aether','endfield'):
            paths=build_inputs(app,load_theme(app,name))
            assert paths==sorted(set(paths)) and scratch not in paths
            assert paths.count(layout)==int(name!='endfield')
            inputs[name]=paths
        assert inputs['steampunk']==inputs['aether']
        # Keep the original path lists, as a stale-build check would.
        def hashes():
            return {name:hashlib.sha256(b''.join(p.read_bytes() for p in paths)).hexdigest()
                    for name,paths in inputs.items()}
        original=layout.read_bytes()
        before=hashes()
        layout.write_bytes(original+b'\n/* dependency check */\n')
        changed=hashes()
        assert {k for k in before if before[k]!=changed[k]}=={'bundle','steampunk','aether'}
        layout.write_bytes(original)
        assert hashes()==before
        print('Layout PASS: bundle, steampunk, aether changed and restored, endfield unchanged',before,changed)
        (temp/'CMakeLists.txt').write_text('cmake_minimum_required(VERSION 3.28)\nproject(theme_probe C)\nset(CMAKE_EXPORT_COMPILE_COMMANDS ON)\nset(SDK_FIRMWARE_TARGET theme_probe)\nadd_library(theme_probe STATIC "${CMAKE_CURRENT_SOURCE_DIR}/apps/usb_display/hub_ui.c")\ninclude("${CMAKE_CURRENT_SOURCE_DIR}/apps/usb_display/ui/theme_build.cmake")\n')
        with (temp/'CMakeLists.txt').open('a') as project:
            project.write(f'target_include_directories(theme_probe PRIVATE "{graphics}" "{assets}" "{assets}/ui/core" "{assets}/ui/themes/handheld_rt")\n')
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
        configure('aether');check('steampunk')
        assert load_theme(app,'aether')==load_theme(app,'steampunk')
        subprocess.run([str(cmake),'-S',str(temp),'-B',str(build),'-DHUB_THEME=bundle',
                        '-DHUB_HSLO=ON'],check=True,stdout=subprocess.DEVNULL)
        selected=json.loads((build/'artifacts/hub-theme.json').read_text())
        assert selected['theme_version']==load_theme(app,'bundle')['version']+'-hslo'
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
    base=Path(__file__).resolve().parent;run(base.parent,Path(os.environ['IM_SDK_ROOT']))
