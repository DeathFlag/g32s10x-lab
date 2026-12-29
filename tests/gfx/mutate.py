"""Mutations run only in a temporary directory. Require an assertion, not a compiler failure."""
import os, subprocess as sp, tempfile, pathlib, signal, resource
P=pathlib.Path
root=P(__file__).resolve().parents[2]
os.chdir(root)
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
def challenge(name,path,old,new,cmd,args=()):
    with tempfile.TemporaryDirectory() as d:
        src=P(d)/P(path).name
        body=P(path).read_text()
        assert old in body
        src.write_text(body.replace(old,new))
        exe=P(d)/"red"
        sp.run(["gcc","-O1","-std=c11",*cmd,str(src),"-o",str(exe)],check=True)
        p=sp.run([str(exe),*args],capture_output=True,timeout=10)
        print(name,p.returncode,p.stderr.decode()[-180:],flush=True)
        assert p.returncode==-signal.SIGABRT and b"Assertion" in p.stderr,name
if __name__=="__main__":
    inc=["-Ilibs/graphics/include"]
    disp=inc+["libs/graphics/graphics565_damage.c","tests/gfx/portable.c"]
    for name,old,new in [
        ("reorder","(int32_t)(count - c->pipeline.retire_scan) > 0","count != c->pipeline.retire_scan"),
        ("duplicate","(int32_t)(count - c->pipeline.retire_scan) > 0","(int32_t)(count - c->pipeline.retire_scan) >= 0"),
        ("lost","c->pipeline.obs_scan_count_errors++;","c->pipeline.retiring=-1;"),
        ("late","if (c->ops->drain_and_reset(c->device)) return -1;","(void)c->ops->drain_and_reset(c->device);")]:
        challenge(name,"libs/graphics/graphics565_swapchain.c",old,new,disp)
    t="libs/graphics/tests/swap/"
    challenge("frozen","ports/soc/g32s10/display.c","proof.address != previous","true",
              inc+["-I"+t+"include","-D_POSIX_C_SOURCE=200809L","-pthread",t+"mock.c",t+"test.c",
                   "libs/graphics/graphics565_swapchain.c","libs/graphics/graphics565_damage.c"],["site_modes"])
    with tempfile.TemporaryDirectory() as work:
        for name,old,new in [
            ("empty","align && address && row","align && address && row"), # special case below
            ("unaligned","!(address % align)","true"),
            ("odd-stride","!(p.stride % align)","true"),
            ("overflow","height-1 <= (p.bytes-row)/p.stride","true"),
            ("invalid-address","p.bytes <= UINTPTR_MAX-address","true")]:
            d=P(work)
            for f in ("gfx.h","gfx_device.h"):
                (d/f).write_bytes((root/"libs/graphics/include"/f).read_bytes())
            code=(d/"gfx.h").read_text()
            if name=="empty":
                old="if (!s || !s->width || !s->height)"
                new="if (s && !s->width) return true; if (!s || !s->height)"
            assert old in code
            (d/"gfx.h").write_text(code.replace(old,new))
            (d/"probe.c").write_text('#include "gfx.h"\n#include <assert.h>\nint main(void){unsigned char data[1056] __attribute__((aligned(16)));gfx_surface_t s={GFX_FMT_RGB565,12,32,{{data,sizeof(data),32}}};'+
                {"empty":"s.width=0;","unaligned":"s.planes[0].data=data+1;","odd-stride":"s.planes[0].stride=33;","overflow":"s.planes[0].stride=SIZE_MAX-1;","invalid-address":"s.planes[0].data=(void*)(UINTPTR_MAX-15);"}[name]+
                'assert(!gfx_surface_valid(&s));}\n')
            sp.run(["gcc",str(d/"probe.c"),"-o",str(d/"probe")],check=True)
            r=sp.run([str(d/"probe")],capture_output=True)
            assert r.returncode==-signal.SIGABRT and b"Assertion" in r.stderr
            print(name,r.returncode,r.stderr.decode().strip())
    route=inc+["-Ilibs/image_accel/include","-Ilibs/image_accel","-Ilibs/image_accel/tests/host/stub",
               "-Ilibs/image_accel/tests/host","-DEXTRA_2D","libs/image_accel/image_accel.c",
               "libs/image_accel/image_accel_reference.c","libs/image_accel/tests/host/mock_backends.c",
               "tests/gfx/route.c"]
    challenge("overlap","libs/graphics/gfx_device.c","!separate(a->planes[0],o->planes[0])","false",route)
    challenge("late-cancel","libs/graphics/gfx_device.c","if (!rc) { c->job=NULL;", "if (true) { c->job=NULL;",route)
