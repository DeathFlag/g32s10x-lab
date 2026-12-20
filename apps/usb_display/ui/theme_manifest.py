"""Shared manifest reader for local tools and hardware-free SDK tests."""
from pathlib import Path
import json,re

def load_theme(app, theme=None):
    app=Path(app).resolve()
    if theme is None:theme=json.loads((app/'theme_config.json').read_text(encoding='utf-8'))['theme']
    if not isinstance(theme,str) or not re.fullmatch(r'[a-z][a-z0-9_]*',theme):raise ValueError('Invalid theme ID')
    if theme=='aether':theme='steampunk'
    if theme=='bundle':
        members=[load_theme(app,member) for member in ('steampunk','endfield')]
        core=(app/'ui/core/hub_version.h').read_text(encoding='utf-8')
        version=re.search(r'^#define HUB_CORE_VERSION "([0-9]+\.[0-9]+\.[0-9]+)"$',core,re.M)
        if not version:raise ValueError('Invalid core version')
        return {'id':theme,'version':version[1],'api':1,'members':members,
                'widgets':list(dict.fromkeys(w for member in members for w in member['widgets']))}
    folder=app/'ui/themes'/theme
    if not (folder/'theme.json').is_file():raise ValueError('Unknown theme: '+theme)
    data=json.loads((folder/'theme.json').read_text(encoding='utf-8'))
    if data.get('id')!=theme or data.get('api')!=1:raise ValueError('Theme ID/API mismatch')
    if not re.fullmatch(r'[0-9]+\.[0-9]+\.[0-9]+',data.get('version','')):raise ValueError('Invalid theme version')
    if not isinstance(data.get('sources'),list) or not data['sources']:raise ValueError('Empty theme sources')
    includes=data.get('includes',[])
    if not isinstance(includes,list):raise ValueError('Invalid theme includes')
    for names,suffix in ((data['sources'],'.c'),(includes,'.inc')):
        for name in names:
            if not isinstance(name,str) or not re.fullmatch(r'[a-zA-Z0-9_/.-]+',name) or not name.endswith(suffix) or name.startswith('/') or '..' in name:
                raise ValueError('Invalid theme file: '+str(name))
            path=(folder/name).resolve()
            if folder.resolve() not in path.parents or not path.is_file():
                raise ValueError('Missing or external theme file: '+name)
    widgets=data.get('widgets')
    if not isinstance(widgets,list) or any(w not in ('glass','nixie') for w in widgets):raise ValueError('Invalid widget list')
    if not (folder/'hub_theme_ball.h').is_file():raise ValueError('Missing hub_theme_ball.h')
    return data

def sources(app, data):
    app=Path(app)
    paths=[app/'hub_ui.c',app/'ui/core/hub_state.c',app/'ui/core/hub_draw.c',app/'ui/core/hub_music.c',app/'ui/core/hub_jpeg_decode.c']
    paths += [app/'ui/themes'/member['id']/name
              for member in data.get('members',[data]) for name in member['sources']]
    paths += [app/'ui/widgets'/('hub_'+w+'.c') for w in dict.fromkeys(data['widgets'])]
    return paths

def write_config(app, data, destination):
    text=(Path(app)/'ui/hub_theme_config.h.in').read_text(encoding='utf-8')
    config={'HUB_THEME_ID':data['id'],'HUB_THEME_VERSION':data['version'],
            'HUB_THEME_API':data['api'],'HUB_THEME_BUNDLE':int(data['id']=='bundle'),
            'HUB_STEAMPUNK_VERSION':'','HUB_ENDFIELD_VERSION':''}
    for member in data.get('members',[]):
        config['HUB_'+member['id'].upper()+'_VERSION']=member['version']
    for key,value in config.items():
        text=text.replace('@'+key+'@',str(value))
    Path(destination).write_text(text,encoding='utf-8')

def build_inputs(app,data):
    """Selected runtime source/header dependencies, excluding other themes/tests."""
    app=Path(app);paths=set(app.glob('*.c'))|set(app.glob('*.h'))|{app/'CMakeLists.txt'}
    paths.update((app/'main').glob('*.h'))
    paths.update(p for p in (app/'ui/core').rglob('*') if p.is_file())
    for member in data.get('members',[data]):
        folder=app/'ui/themes'/member['id']
        paths.update(folder/name for name in member.get('includes',[]))
        paths.update(p for p in folder.rglob('*')
                     if p.is_file() and p.suffix in ('.c','.h','.json'))
    if 'members' in data:paths.add(app/'ui/hub_theme_workspace.h')
    paths.update(app/'ui'/name for name in ('hub_theme.h','hub_theme_config.h.in','theme_build.cmake'))
    for widget in data['widgets']:
        paths.update(app/'ui/widgets'/('hub_'+widget+ext) for ext in ('.c','.h'))
        if widget=='nixie':paths.update((app/'ui/widgets/nixie').glob('*.h'))
    return sorted(paths)
