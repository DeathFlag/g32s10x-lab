"""Shared manifest reader for local tools and hardware-free SDK tests."""
from pathlib import Path
import json,re

def load_theme(app, theme=None):
    app=Path(app).resolve()
    if theme is None:theme=json.loads((app/'theme_config.json').read_text(encoding='utf-8'))['theme']
    if not isinstance(theme,str) or not re.fullmatch(r'[a-z][a-z0-9_]*',theme):raise ValueError('Invalid theme ID')
    folder=app/'ui/themes'/theme
    if not (folder/'theme.json').is_file():raise ValueError('Unknown theme: '+theme)
    data=json.loads((folder/'theme.json').read_text(encoding='utf-8'))
    if data.get('id')!=theme or data.get('api')!=1:raise ValueError('Theme ID/API mismatch')
    if not re.fullmatch(r'[0-9]+\.[0-9]+\.[0-9]+',data.get('version','')):raise ValueError('Invalid theme version')
    if not isinstance(data.get('sources'),list) or not data['sources']:raise ValueError('Empty theme sources')
    for name in data['sources']:
        if not isinstance(name,str) or not re.fullmatch(r'[a-zA-Z0-9_/.-]+\.c',name) or name.startswith('/') or '..' in name:
            raise ValueError('Theme source must stay inside its directory')
        path=(folder/name).resolve()
        try:path.relative_to(folder.resolve())
        except ValueError:raise ValueError('Theme source escapes its directory')
        if not path.is_file():raise ValueError('Missing theme source: '+name)
    widgets=data.get('widgets')
    if not isinstance(widgets,list) or any(w not in ('glass','nixie') for w in widgets):raise ValueError('Invalid widget list')
    if not (folder/'hub_theme_ball.h').is_file():raise ValueError('Missing hub_theme_ball.h')
    return data

def sources(app, data):
    app=Path(app)
    paths=[app/'hub_ui.c',app/'ui/core/hub_state.c',app/'ui/core/hub_draw.c',app/'ui/core/hub_music.c']
    paths += [app/'ui/themes'/data['id']/name for name in data['sources']]
    paths += [app/'ui/widgets'/('hub_'+w+'.c') for w in dict.fromkeys(data['widgets'])]
    return paths

def write_config(app, data, destination):
    text=(Path(app)/'ui/hub_theme_config.h.in').read_text(encoding='utf-8')
    for key,value in {'HUB_THEME_ID':data['id'],'HUB_THEME_VERSION':data['version'],'HUB_THEME_API':data['api']}.items():text=text.replace('@'+key+'@',str(value))
    Path(destination).write_text(text,encoding='utf-8')

def build_inputs(app,data):
    """Selected runtime source/header dependencies, excluding other themes/tests."""
    app=Path(app);paths=set(app.glob('*.c'))|set(app.glob('*.h'))|{app/'CMakeLists.txt'}
    paths.update((app/'main').glob('*.h'))
    paths.update(p for p in (app/'ui/core').rglob('*') if p.is_file())
    paths.update(p for p in (app/'ui/themes'/data['id']).rglob('*') if p.is_file() and p.suffix in ('.c','.h','.json'))
    paths.update(app/'ui'/name for name in ('hub_theme.h','hub_theme_config.h.in','theme_build.cmake'))
    for widget in data['widgets']:
        paths.update(app/'ui/widgets'/('hub_'+widget+ext) for ext in ('.c','.h'))
        if widget=='nixie':paths.update((app/'ui/widgets/nixie').glob('*.h'))
    return sorted(paths)
