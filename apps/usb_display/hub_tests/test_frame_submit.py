"""Extract and execute the production DPU submit function with hardware mocks."""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import uuid


def _make_temp_dir():
    path = Path(tempfile.gettempdir()) / ("fb_dpu_submit_" + uuid.uuid4().hex)
    path.mkdir()
    return path


def _mask_c(source):
    """Blank C comments and literals while preserving character offsets."""
    chars = list(source)
    i = 0
    n = len(source)
    state = "code"
    while i < n:
        c = source[i]
        if state == "code":
            if c == "/" and i + 1 < n and source[i + 1] == "/":
                chars[i] = chars[i + 1] = " "
                i += 2
                state = "line"
                continue
            if c == "/" and i + 1 < n and source[i + 1] == "*":
                chars[i] = chars[i + 1] = " "
                i += 2
                state = "block"
                continue
            if c in ('"', "'"):
                chars[i] = " "
                state = "string" if c == '"' else "char"
        elif state == "line":
            if c == "\n":
                state = "code"
            else:
                chars[i] = " "
        elif state == "block":
            if c == "*" and i + 1 < n and source[i + 1] == "/":
                chars[i] = chars[i + 1] = " "
                i += 2
                state = "code"
                continue
            if c != "\n":
                chars[i] = " "
        else:  # string or char literal
            if c == "\\" and i + 1 < n:
                if c != "\n":
                    chars[i] = " "
                if source[i + 1] != "\n":
                    chars[i + 1] = " "
                i += 2
                continue
            if (state == "string" and c == '"') or (state == "char" and c == "'"):
                chars[i] = " "
                state = "code"
            elif c != "\n":
                chars[i] = " "
        i += 1
    return "".join(chars)


def _matching_brace(masked, opening):
    depth = 0
    for i in range(opening, len(masked)):
        if masked[i] == "{":
            depth += 1
        elif masked[i] == "}":
            depth -= 1
            if depth == 0:
                return i
    raise ValueError("unbalanced braces in production function")


def _static_defs(source, masked, end_limit=None):
    if end_limit is None:
        end_limit = len(masked)
    pattern = re.compile(
        r"\bstatic\s+error_code_t\s+([A-Za-z_]\w*)\s*\(([^;{}]*)\)\s*\{",
        re.S,
    )
    result = []
    for match in pattern.finditer(masked, 0, end_limit):
        opening = match.end() - 1
        closing = _matching_brace(masked, opening)
        result.append(
            {
                "name": match.group(1),
                "params": match.group(2),
                "start": match.start(),
                "end": closing + 1,
                "open": opening,
                "close": closing,
                "text": source[match.start() : closing + 1],
                "masked_body": masked[opening + 1 : closing],
            }
        )
    return result


def _split_top_level(text):
    parts = []
    depth = 0
    start = 0
    for i, c in enumerate(text):
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        elif c == "," and depth == 0:
            parts.append(text[start:i])
            start = i + 1
    parts.append(text[start:])
    return parts


def _call_arguments(masked_text, name):
    calls = []
    for match in re.finditer(r"\b" + re.escape(name) + r"\s*\(", masked_text):
        opening = match.end() - 1
        depth = 0
        closing = None
        for i in range(opening, len(masked_text)):
            if masked_text[i] == "(":
                depth += 1
            elif masked_text[i] == ")":
                depth -= 1
                if depth == 0:
                    closing = i
                    break
        if closing is not None:
            calls.append(masked_text[opening + 1 : closing])
    return calls


def _is_call_expression(masked_body, target_name):
    statements = [s for s in masked_body.split(";") if s.strip()]
    if len(statements) != 1:
        return False
    return (
        re.match(
            r"^\s*return\s+"
            + re.escape(target_name)
            + r"\s*\((.*)\)\s*$",
            statements[0],
            re.S,
        )
        is not None
    )


def _is_thin_wrapper(wrapper, target=None):
    """Whether the body only returns a call to the real pan implementation."""
    statements = [s for s in wrapper["masked_body"].split(";") if s.strip()]
    if len(statements) != 1:
        return False
    if target is None:
        return (
            re.match(
                r"^\s*return\s+([A-Za-z_]\w*)\s*\((.*)\)\s*$",
                statements[0],
                re.S,
            )
            is not None
        )
    calls = _call_arguments(wrapper["masked_body"], target["name"])
    return len(calls) == 1 and _is_call_expression(
        wrapper["masked_body"], target["name"]
    )


def _extract_submit_function(source):
    """Extract fb_dpu_pan_display and, for a thin adapter, its real target."""
    masked = _mask_c(source)
    definitions = _static_defs(source, masked)
    wrapper = next(
        (item for item in definitions if item["name"] == "fb_dpu_pan_display"),
        None,
    )
    if wrapper is None:
        raise ValueError("static error_code_t fb_dpu_pan_display implementation not found")

    earlier = [
        item
        for item in _static_defs(source, masked, wrapper["start"])
        if item["name"] != "fb_dpu_pan_display"
    ]
    body = wrapper["masked_body"]
    if _is_thin_wrapper(wrapper):
        candidates = []
        for candidate in earlier:
            params = _split_top_level(candidate["params"])
            if len(params) < 3:
                continue
            first = re.sub(r"\s+", " ", params[0].strip())
            second = re.sub(r"\s+", " ", params[1].strip())
            third = re.sub(r"\s+", " ", params[2].strip())
            if "fb_device_t" not in first or "*" not in first:
                continue
            if "uint32_t" not in second:
                continue
            if not re.search(r"\bvoid\s*\*", third):
                continue
            calls = _call_arguments(body, candidate["name"])
            if not calls:
                continue
            for args in calls:
                split = _split_top_level(args)
                if len(split) >= 3 and re.search(r"\bNULL\b", split[2]):
                    candidates.append(candidate)
                    break
        if not candidates:
            return wrapper["text"]
        implementation = candidates[0]
        if not _is_thin_wrapper(wrapper, implementation):
            return wrapper["text"]
        return implementation["text"] + "\n\n" + wrapper["text"]

    return wrapper["text"]


def run(sdk):
    source = (sdk / "code/middleware/fb/src/fb_dpu_g32s10.c").read_text()
    function = _extract_submit_function(source)
    from test_frame_submit_generation import run as test_generation, uses_generation_api

    if uses_generation_api(function):
        test_generation(function)
        return
    code = _mask_c(function)
    defines = []
    legacy_features = {
        "fb_dpu_make_internal_layer": "TEST_NEED_MAKE_LAYER",
        "fb_dpu_clean_memory_layer": "TEST_NEED_CLEAN_LAYER",
        "fb_dpu_wait_frame_end": "TEST_NEED_WAIT_FRAME_END",
        "hal_dpu_clear_irq_status": "TEST_NEED_CLEAR_IRQ",
        "hal_dpu_config_frame": "TEST_NEED_CONFIG",
        "hal_dpu_commit_frame": "TEST_NEED_COMMIT",
        "os_enter_critical": "TEST_NEED_ENTER_CRITICAL",
        "os_exit_critical": "TEST_NEED_EXIT_CRITICAL",
        "os_mutex_lock": "TEST_NEED_MUTEX_LOCK",
        "os_mutex_unlock": "TEST_NEED_MUTEX_UNLOCK",
        "cfg_lock": "TEST_NEED_MUTEX_FIELDS",
        "submit_lock": "TEST_NEED_MUTEX_FIELDS",
    }
    for symbol, macro in legacy_features.items():
        if re.search(r"\b" + re.escape(symbol) + r"\b", code) and f"#define {macro}" not in defines:
            defines.append(f"#define {macro} 1")
    mocks = "\n".join(defines) + r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef int error_code_t;
typedef struct {int unused;} fb_layer_config_t;
typedef struct {int interface;} panel_t;
typedef struct {void *dpux;bool is_enabled,user_config_enabled,frame_in_flight;
    unsigned last_irq_status;
#ifdef TEST_NEED_MUTEX_FIELDS
    int cfg_lock,submit_lock;
#endif
    panel_t *panel;fb_layer_config_t user_config;
    struct {unsigned width,height,frame_count;} info;} fb_dpu_state_t;
typedef struct {void *user_ctx;} fb_device_t;
#define IM_OK 0
#define IM_ERR_NOT_READY -1
#define LCD_PANEL_IF_SLCD 2
#define DPU_IRQ_MASK_ALL 0xffff
#define IM_CHECK_SCOPE_STATE 0
#define IM_PARAM_CHECK(x) assert(x)
#define IM_STATE_CHECK_RETURN(scope,condition,error) do{if(!(condition))return error;}while(0)
static int waits,configs,commits,wait_error,commit_error;
static int critical;
#if defined(TEST_NEED_MUTEX_LOCK) || defined(TEST_NEED_MUTEX_UNLOCK)
static int locks;
#endif
#ifdef TEST_NEED_MAKE_LAYER
static void fb_dpu_make_internal_layer(fb_dpu_state_t *s,uint32_t i,fb_layer_config_t *l){(void)s;(void)i;(void)l;}
#endif
#ifdef TEST_NEED_CLEAN_LAYER
static void fb_dpu_clean_memory_layer(fb_layer_config_t *l){(void)l;}
#endif
#ifdef TEST_NEED_WAIT_FRAME_END
static int fb_dpu_wait_frame_end(fb_dpu_state_t *s){(void)s;waits++;return wait_error;}
#endif
#ifdef TEST_NEED_CLEAR_IRQ
static int hal_dpu_clear_irq_status(void *d,unsigned m){(void)d;(void)m;assert(waits>0);return 0;}
#endif
#ifdef TEST_NEED_CONFIG
static int hal_dpu_config_frame(void *d,fb_layer_config_t *l,unsigned w,unsigned h,bool stop,bool irq){
    (void)d;(void)l;(void)w;(void)h;(void)stop;(void)irq;assert(waits>0);configs++;return 0;}
#endif
#ifdef TEST_NEED_COMMIT
static int hal_dpu_commit_frame(void *d){(void)d;commits++;return commit_error;}
#endif
#ifdef TEST_NEED_ENTER_CRITICAL
static void os_enter_critical(void){critical++;}
#endif
#ifdef TEST_NEED_EXIT_CRITICAL
static void os_exit_critical(void){assert(critical>0);critical--;}
#endif
#ifdef TEST_NEED_MUTEX_LOCK
static void os_mutex_lock(int *lock){assert(lock!=NULL);assert(!*lock);*lock=1;locks++;}
#endif
#ifdef TEST_NEED_MUTEX_UNLOCK
static void os_mutex_unlock(int *lock){assert(lock!=NULL);assert(*lock);*lock=0;locks--;}
#endif
'''
    main = r'''
int main(void){
    panel_t panel={3};fb_dpu_state_t state={.is_enabled=true,.user_config_enabled=true,.panel=&panel};
    fb_device_t dev={&state};
    for(int mode=2;mode<=3;mode++){
        panel.interface=mode;waits=configs=commits=0;wait_error=-7;
        assert(fb_dpu_pan_display(&dev,0)==-7);assert(waits==1&&configs==0&&commits==0);
#ifdef TEST_NEED_MUTEX_FIELDS
        assert(state.cfg_lock==0&&state.submit_lock==0);
#endif
#if defined(TEST_NEED_MUTEX_LOCK) || defined(TEST_NEED_MUTEX_UNLOCK)
        assert(locks==0);
#endif
        assert(critical==0);
        wait_error=0;waits=0;assert(fb_dpu_pan_display(&dev,0)==0);
        assert(configs==1&&commits==1&&state.frame_in_flight);
#ifdef CONFIG_MIDDLEWARE_FB_DPU_NONBLOCK
        assert(waits==1);
#else
        assert(waits==(mode==2?1:2));
#endif
#ifdef TEST_NEED_MUTEX_FIELDS
        assert(state.cfg_lock==0&&state.submit_lock==0);
#endif
#if defined(TEST_NEED_MUTEX_LOCK) || defined(TEST_NEED_MUTEX_UNLOCK)
        assert(locks==0);
#endif
        assert(critical==0);
        commit_error=-8;assert(fb_dpu_pan_display(&dev,0)==-8);assert(!state.frame_in_flight);
#ifdef TEST_NEED_MUTEX_FIELDS
        assert(state.cfg_lock==0&&state.submit_lock==0);
#endif
#if defined(TEST_NEED_MUTEX_LOCK) || defined(TEST_NEED_MUTEX_UNLOCK)
        assert(locks==0);
#endif
        assert(critical==0);
        commit_error=0;
    }
    return 0;
}
'''
    d = _make_temp_dir()
    try:
        p = d / "submit.c"
        p.write_text(mocks + function + main)
        for nonblock in (True, False):
            cmd = [
                "gcc",
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsanitize=undefined",
                str(p),
                "-o",
                str(d / "test"),
            ]
            if nonblock:
                cmd.append("-DCONFIG_MIDDLEWARE_FB_DPU_NONBLOCK")
            subprocess.run(cmd, check=True)
            subprocess.run([str(d / "test")], check=True)
    finally:
        shutil.rmtree(d, ignore_errors=True)
    print("DPU: SLCD/DSI wait before descriptor changes, timeout abort, commit failure, blocking/nonblocking PASS")
