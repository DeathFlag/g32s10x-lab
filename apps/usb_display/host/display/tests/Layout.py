"""Pass genuine extracted paths to the isolated test executable only."""
import sys, tempfile, shutil, subprocess, zipfile
from pathlib import Path
if not __debug__:raise SystemExit('Enable assertions')
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from package import check,filename,members
root,tests=map(lambda p:Path(p).resolve(),sys.argv[1:3])
check(root)
def exercise(folder,kind):
    subprocess.run([tests/'Connect.exe','--layout',folder,kind],check=True,timeout=15,cwd=tests)
with tempfile.TemporaryDirectory(prefix='用户 试用 ') as tmp:
    w=Path(tmp)
    full=w/'完整 用户包'
    with zipfile.ZipFile(root/filename) as z:z.extractall(full)
    exercise(full,'full')
    basic=w/'仅 基础版'
    basic.mkdir()
    for key in members[:3]:shutil.copyfile(full/key,basic/key)
    exercise(basic,'bare')
    moved=w/'HubMusic 2.26 移动 后的目录'
    shutil.copytree(full,moved)
    exercise(moved,'full')
    wrong=w/'错误 目录'
    shutil.copytree(basic,wrong)
    shutil.copyfile(full/members[3],wrong/'HubMusic.exe')
    exercise(wrong,'wrong')
    changed=w/'替换'
    shutil.copytree(basic,changed)
    (changed/'Music').mkdir()
    (changed/members[3]).write_bytes(b'not executable')
    exercise(changed,'replaced')
    shutil.copytree(full/'Music',basic/'Music')
    exercise(basic,'restored')
    if len(sys.argv)>3:exercise(Path(sys.argv[3]).resolve(),'lab')
