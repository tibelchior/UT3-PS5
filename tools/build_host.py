#!/usr/bin/env python3
"""Linux host build of the lifted UT3 + Win32/D3D9 host layer (runs inside the ut3-host-build container).

/src   = pc_decomp_ut3 clone with generated/ (read-only)
/work  = this project (host/ has our patched copies of host files)
/build = object cache + output (a docker volume)
Only what proves the host layer on a desktop Linux: no DXVK, no vkd3d, no JNI, no call-protocol analysis.
"""
import json, os, re, subprocess, sys, shutil, hashlib
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

PS5 = os.environ.get("PS5") == "1"     # cross-compile for Prospero (static library) instead of the Linux host binary
SRC, WORK = Path("/src"), Path("/work")
BUILD = Path(os.environ.get("BUILD_DIR", "/build/ut3-ps5" if PS5 else "/build"))
sys.path.insert(0, str(SRC / "tools"))
from build_android import WRAPS, MOJO_SOURCES, SEPARATED_HOST_SOURCES   # noqa: E402

OPT = os.environ.get("OPT", "-O1")
JOBS = int(os.environ.get("JOBS", os.cpu_count() or 4))
ONLY = os.environ.get("ONLY")             # substring filter, for quick tests
SKIP_HOST = {"android_main.c", "d3d9_dxvk.c", "hlsl_vkd3d.c"}   # replaced by host/*.c stubs
DXVK_GEN = os.environ.get("DXVK_GEN")     # PS5 title: the DXVK bridge's generated includes (tools/container/lib.sh); d3d9_dxvk.c is built then
if PS5 and DXVK_GEN: SKIP_HOST.discard("d3d9_dxvk.c")

# Lines that only matter when tracing something: left out unless UT3_VERBOSE_LOG is set (<data>/verbose-log on the console).
LOG_NOISE = r"""static int ut3_log_noise(const char *fmt)
{
    static const char *const noise[] = {"HeapFree(", "has no host implementation", "[network] blocking recv", "[dxvk] call ",
        "[dxvk] frame ", "[hitch]", "[openal] play", "[openal] submitted", "[void] lifted ", "[void] mapped ", "LoadLibrary(",
        "probe hint", "[padmenu] pointer", "[loading] movie ticked", "[loading] movie skip", "[native-", "[dsound]"};
    static int verbose = -1;
    if (verbose < 0) verbose = getenv("UT3_VERBOSE_LOG") != NULL;
    if (verbose) return 0;
    for (unsigned i = 0; i < sizeof noise / sizeof noise[0]; ++i)
        if (strstr(fmt, noise[i])) return 1;
    return 0;
}
"""
APPEND = {}
APPEND["input.c"] = """
int ut3_pad_game(int present, unsigned buttons, unsigned lt, unsigned rt, int lx, int ly, int rx, int ry)
{ return pad_set(present, buttons, lt, rt, lx, ly, rx, ry); }
void ut3_movie_skip_request(void) { __atomic_add_fetch(&movie_skip_requests, 1u, __ATOMIC_RELEASE); }
"""
# Is a menu open? 1 when an active UI scene shows the mouse pointer (the HUD's scenes do not), 0 when none does, -1 unknown
# (the caller does not own the machine). *x, *y: the pointer where the game's UI has it.
APPEND["touch_game.c"] = """
int ut3_ui_state(int *x, int *y)
{
    static uint32_t class_[4], offset_viewport, offset_controller, offset_client, offset_scenes, offset_mouse;
    uint32_t engine, viewport, controller, client, cls, list, count, scene, value;
    if (!void_machine_is_owned || !void_machine_is_owned()) return -1;
    if (!touch_read32(0x01DEB464u, &engine) || !touch_member(engine, CLASS_OFFSET, &cls)) return 0;
    if (cls != class_[0]) { class_[0] = cls; offset_viewport = touch_property(cls, "GameViewport", "ObjectProperty"); }
    if (!offset_viewport || !touch_member(engine, offset_viewport, &viewport) || !touch_member(viewport, CLASS_OFFSET, &cls)) return 0;
    if (cls != class_[1]) { class_[1] = cls; offset_controller = touch_property(cls, "UIController", "ObjectProperty"); }
    if (!offset_controller || !touch_member(viewport, offset_controller, &controller) || !touch_member(controller, CLASS_OFFSET, &cls)) return 0;
    if (cls != class_[2]) { class_[2] = cls; offset_client = touch_property(cls, "SceneClient", "ObjectProperty"); }
    if (!offset_client || !touch_member(controller, offset_client, &client) || !touch_member(client, CLASS_OFFSET, &cls)) return 0;
    if (cls != class_[3]) {
        class_[3] = cls;
        offset_scenes = touch_property(cls, "ActiveScenes", "ArrayProperty");
        offset_mouse = touch_property(cls, "MousePosition", "StructProperty");
        void_log("[padmenu] UI scene client: ActiveScenes +%X, MousePosition +%X", offset_scenes, offset_mouse);
    }
    if (offset_mouse && touch_member(client, offset_mouse, &value)) *x = (int)value;
    if (offset_mouse && touch_member(client, offset_mouse + 4, &value)) *y = (int)value;
    if (!offset_scenes || !touch_member(client, offset_scenes, &list) || !touch_member(client, offset_scenes + 4, &count) || count > 64) return 0;
    for (uint32_t i = 0; i < count; ++i) {
        static uint32_t scene_class[16], scene_offset[16], scene_mask[16], known;
        uint32_t k = 0, field, shown;
        if (!touch_read32(list + i * 4, &scene) || !touch_member(scene, CLASS_OFFSET, &cls)) continue;
        while (k < known && scene_class[k] != cls) ++k;
        if (k == known) {
            if (known == 16) known = k = 0;
            scene_class[k] = cls; scene_offset[k] = scene_mask[k] = 0;
            field = touch_field(cls, "bDisplayCursor", "BoolProperty");
            if (field && touch_member(field, PROPERTY_OFFSET, &scene_offset[k])) touch_member(field, 0x84, &scene_mask[k]);
            ++known;
        }
        if (scene_mask[k] && touch_member(scene, scene_offset[k], &shown) && (shown & scene_mask[k])) return 1;
    }
    return 0;
}
"""
# An uncaught guest throw (UE3: a failed check/appErrorf throws int 1) says why: print the strings (assertion, file, message)
# and the UT3.exe return addresses left on the guest stack above the throw.
EH_DUMP = r"""
static int eh_text(uint32_t va, char *out, int cap)
{
    if (va < 0x10000u || !void_vm_readable(va, 12)) return 0;
    int wide = MEM8(va) && !MEM8(va + 1) && MEM8(va + 2) && !MEM8(va + 3), step = wide ? 2 : 1, n = 0;
    while (n < cap - 1) {
        uint32_t at = va + (uint32_t)(n * step);
        if (!void_vm_readable(at, (uint32_t)step)) break;
        unsigned c = wide ? MEM16(at) : MEM8(at);
        if (!c) break;
        if (c == 10 || c == 13 || c == 9) c = ' ';
        if (c < 32 || c > 126) return 0;
        out[n++] = (char)c;
    }
    out[n] = 0;
    return n >= 8 ? n : 0;
}
static void eh_dump_guest_stack(void)
{
    char text[400];
    uint32_t seen[40]; int strings = 0, calls = 0;
    for (uint32_t i = 0; i < 6000 && (strings < 40 || calls < 48); ++i) {
        uint32_t at = g_esp + 4 * i;
        if (!void_vm_readable(at, 4)) break;
        uint32_t v = MEM32(at);
        if (calls < 48 && v >= 0x401000u && v < 0x1700000u && void_vm_readable(v - 5, 5) &&
            (MEM8(v - 5) == 0xE8 || (MEM8(v - 2) == 0xFF && (MEM8(v - 1) & 0x38) == 0x10) || (MEM8(v - 3) == 0xFF && (MEM8(v - 2) & 0x38) == 0x10))) {
            void_log("[eh] stack +%04X: return %08X", 4 * i, v); ++calls;
        } else if (strings < 40 && eh_text(v, text, sizeof text)) {
            int k = 0; while (k < strings && seen[k] != v) ++k;
            if (k == strings) { seen[strings++] = v; void_log("[eh] stack +%04X: %08X \"%s\"", 4 * i, v, text); }
        }
    }
}
static void throw_cxx("""
PATCH = {
    "d3d9_dxvk.c": [(r'"\.\./\.\./build/dxvk/guest_methods\.inc"', '"' + str(DXVK_GEN) + '/guest_methods.inc"'), (r'"\.\./dxvk/query_wait\.inc"', '"/src/android/dxvk/query_wait.inc"')],   # glibc 2.42 math.h declares canonicalize()
    "system.c": [(r"\bcanonicalize\b", "ut3_canonicalize")],
    "loading.c": [(r"\nvoid void_loading_init\(void\)\n\{", "\nextern void ut3_tweaks_init(void);\nvoid void_loading_init(void)\n{\n    ut3_tweaks_init();"),
        (r"void void_loading_movie_input\(void\) \{ movie_service\(0\); \}", "extern void ut3_tweaks_pump(void); extern void ut3_padmenu_pump(void);\nvoid void_loading_movie_input(void) { movie_service(0); ut3_tweaks_pump(); ut3_padmenu_pump(); }")],
    # The game looks for some 19,000 language files in the profile folder, where there are none: its listing is cached as the
    # installation's is (every change of it by the game goes through files.c, which drops the listing).
    "files.c": [(r"return under\(dir, game_root\) \|\| under\(dir, overlay_root\);", "static char documents[1100];\n    if (!documents[0]) snprintf(documents, sizeof documents, \"%s/Documents\", data_root);\n    return under(dir, game_root) || under(dir, overlay_root) || under(dir, documents);")],
    # One full-screen window: the pointer is never clipped to a rectangle (one kept from before a change of resolution left
    # the edges of the screen out of reach), and the window stays at the top left.
    "input.c": [(r"cursor_clip_active = rect != NULL;", "cursor_clip_active = 0;")],
    "user32.c": [(r"if \(!\(flags & 0x0002u\)\) \{ w->x = \(int\)ARG\(2\); w->y = \(int\)ARG\(3\); \}", "if (w->parent) { if (!(flags & 0x0002u)) { w->x = (int)ARG(2); w->y = (int)ARG(3); } } else w->x = w->y = 0;"),
        (r"w->x = \(int\)ARG\(1\); w->y = \(int\)ARG\(2\); w->w = \(int\)ARG\(3\);", "w->x = w->parent ? (int)ARG(1) : 0; w->y = w->parent ? (int)ARG(2) : 0; w->w = (int)ARG(3);"),
        (r"(    snprintf\(w->title, sizeof w->title, \"%s\", title \? title : \"\"\);)", "    if (!parent) w->x = w->y = w->normal_x = w->normal_y = 0;\n\\1")],
    "core.c": [(r"(static void log_va\(const char \*fmt, va_list ap\)\n\{)", "#include <time.h>\n" + LOG_NOISE + "\\1\n    if (ut3_log_noise(fmt)) return;\n    static struct timespec ut3_t0; struct timespec ut3_t; clock_gettime(CLOCK_MONOTONIC, &ut3_t); if (!ut3_t0.tv_sec) ut3_t0 = ut3_t;\n    double ut3_s = (double)(ut3_t.tv_sec - ut3_t0.tv_sec) + (double)(ut3_t.tv_nsec - ut3_t0.tv_nsec) * 1e-9;"),
               (r'fprintf\(stderr, "%s\\n", line\);', lambda m: 'fprintf(stderr, "%8.2f %s\\n", ut3_s, line);')],
    "eh.c": [(r"\nstatic void throw_cxx\(", lambda m: EH_DUMP),
             (r"(    void_lift_trap\(g_cur_func, \"uncaught guest MSVC C\+\+ exception\"\);)", "    eh_dump_guest_stack();\n\\1")],
}
# OpenAL Soft is linked in, on the host as in the title (no EAX there: the game then uses plain EFX or none).
PATCH["openal.c"] = [(r"static void load_native\(void\)\n\{.*?\n\}\n", lambda m: """
extern void alcDevicePauseSOFT(ALCdevice *);
extern void alcDeviceResumeSOFT(ALCdevice *);
static ALenum eax_none(const void *g, ALuint a, ALuint b, void *c, ALuint d) { (void)g; (void)a; (void)b; (void)c; (void)d; return AL_INVALID_OPERATION; }
static void load_native(void)
{
#define LOAD(name) N.name = name;
    OPENAL_ROUTES(LOAD)
#undef LOAD
    native_pause = alcDevicePauseSOFT;
    native_resume = alcDeviceResumeSOFT;
    native_reopen = (__typeof__(native_reopen))alcGetProcAddress(NULL, "alcReopenDeviceSOFT");
    native_eax_set = eax_none;
    native_eax_get = eax_none;
    native_ok = 1;
    void_log("[openal] OpenAL Soft, linked in");
}
""")]
if PS5:
    PATCH["core.c"] = PATCH["core.c"] + [(r'log_file = path \? fopen\(path, "w"\) : NULL;', "log_file = NULL;")]
    PATCH["main.c"] = [(r"\nint main\(", "\nint ut3_cli_main("),
                         # Ending the process from inside makes the console report an error: the system is asked to close the title first
                         (r"    _exit\(\(int\)code\);", "    { extern void ut3_ps5_quit(int); ut3_ps5_quit((int)code); }\n    _exit((int)code);"),
                         (r"setvbuf\(stderr, NULL, _IONBF, 0\);", "setvbuf(stderr, NULL, _IOFBF, 1 << 16);"),
                       (r'snprintf\(log_path, sizeof log_path, "%s/ut3.log", data\)', 'snprintf(log_path, sizeof log_path, "/dev/null%.0s", data)')]   # one log: stderr -> data/ut3.log (ps5_main.cpp)   # the title has its own main (ps5/glue/ps5_main.cpp)
    PATCH["network.c"] = [(r"accept4\(([^,]+),([^,]+),([^,]+),\s*SOCK_CLOEXEC\)", r"accept(\1,\2,\3)"),
        # a blocking receive that nothing answers would freeze the game thread for good: give up after 0.5 s, 0.1 s for UDP (as a timed-out Winsock call)
        (r"(    if \(blocking\) void_blocking_begin\(\);\s*do got = recvfrom\(fd, GPTR\(buffer\), size, host_flags,)",
         "    if (blocking) {\n        struct pollfd ut3p = { fd, POLLIN, 0 };\n        int ut3r;\n        void_blocking_begin();\n        do ut3r = poll(&ut3p, 1, datagram ? 100 : 500); while (ut3r < 0 && errno == EINTR);\n        void_blocking_end();\n        if (ut3r == 0) {\n            static int ut3n;\n            if (ut3n++ < 40) void_log(\"[network] blocking recv timed out (socket type %d, slot %d)\", slot >= 0 ? sockets[slot].type : -1, slot);\n            return fail(10060);\n        }\n    }\n\\1")]
    PATCH["memory.c"] = [
        (r"void \*got = mmap\(want, VOID_GUEST_SPAN, PROT_NONE,\s*MAP_PRIVATE \| MAP_ANONYMOUS \| MAP_NORESERVE, -1, 0\);", "void *got = ps5_win_reserve(want, VOID_GUEST_SPAN);"),
        (r"munmap\(got, VOID_GUEST_SPAN\);", "(void)0;"),
        (r"mprotect\(", "ps5_win_protect("),
        (r"madvise\(GPTR\(run << 12\), \(size_t\)\(end - run\) << 12, MADV_DONTNEED\);", "ps5_win_decommit(GPTR(run << 12), (size_t)(end - run) << 12);"),
        (r"mmap\(host, span, PROT_NONE, MAP_PRIVATE \| MAP_ANONYMOUS \| MAP_FIXED \| MAP_NORESERVE, -1, 0\);", "ps5_win_decommit(host, span);"),
        (r"void \*host = mmap\(GPTR\(base\), span, prot, \(shared \? MAP_SHARED : MAP_PRIVATE\) \| MAP_FIXED, fd, \(off_t\)offset\);", "void *host = ps5_win_map_file(GPTR(base), span, prot, fd, (off_t)offset);"),
        (r"#define ONLY_MSPACES 1", "#define create_mspace ut3_create_mspace\n#define create_mspace_with_base ut3_create_mspace_with_base\n#define destroy_mspace ut3_destroy_mspace\n#define mspace_track_large_chunks ut3_mspace_track_large_chunks\n#define mspace_malloc ut3_mspace_malloc\n#define mspace_free ut3_mspace_free\n#define mspace_calloc ut3_mspace_calloc\n#define mspace_realloc ut3_mspace_realloc\n#define mspace_realloc_in_place ut3_mspace_realloc_in_place\n#define mspace_memalign ut3_mspace_memalign\n#define mspace_independent_calloc ut3_mspace_independent_calloc\n#define mspace_independent_comalloc ut3_mspace_independent_comalloc\n#define mspace_bulk_free ut3_mspace_bulk_free\n#define mspace_trim ut3_mspace_trim\n#define mspace_malloc_stats ut3_mspace_malloc_stats\n#define mspace_footprint ut3_mspace_footprint\n#define mspace_max_footprint ut3_mspace_max_footprint\n#define mspace_footprint_limit ut3_mspace_footprint_limit\n#define mspace_set_footprint_limit ut3_mspace_set_footprint_limit\n#define mspace_inspect_all ut3_mspace_inspect_all\n#define mspace_mallinfo ut3_mspace_mallinfo\n#define mspace_usable_size ut3_mspace_usable_size\n#define mspace_mallopt ut3_mspace_mallopt\n#define ONLY_MSPACES 1"),
        (r'#include "host.h"', '#include "host.h"\n#include <sys/types.h>\nvoid *ps5_win_reserve(void *want, size_t bytes); int ps5_win_protect(void *addr, size_t len, int prot);\nint ps5_win_decommit(void *addr, size_t len); void *ps5_win_map_file(void *addr, size_t len, int prot, int fd, off_t offset);'),
    ]
    PATCH["guest_mem.c"] = [(r"0x2000000000", "0x1000000000")]
    PATCH["threads.c"] = [(r"\bmlock\b", "ut3_mlock"),
        (r"#define HOST_STACK_SIZE \(32u << 20\)", "#define HOST_STACK_SIZE (4u << 20)"),   # the console charges thread stacks to a small budget
        (r"if \(pthread_create\(&t->pt, &attr, thread_main, t\)\) \{", "int ut3_rc = pthread_create(&t->pt, &attr, thread_main, t);\n    if (ut3_rc) {\n        void_log(\"[void] CreateThread: pthread_create failed: %d (%s)\", ut3_rc, strerror(ut3_rc));"),
        ]    # clashes with sys/mman.h
    for f in ("adpf.c", "d3d9_thread.c"): PATCH[f] = [(r"syscall\(SYS_gettid\)", "ut3_gettid()")]
import platform
X86 = PS5 or platform.machine() in ("x86_64", "AMD64")
if X86:   # the upstream runtime is the ARM64 model; these are the only places that tie it to ARM64
    PATCH["kernel32.c"] = [
        (r"static inline uint64_t qpc_counter\(void\)\n\{.*?\n\}\n",
         "static inline uint64_t qpc_counter(void)\n{ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }\n"),
        (r'__asm__ volatile\("mrs %0, cntfrq_el0" : "=r"\(freq\)\);', "freq = 1000000000ull;"),
        (r"qpc_self_sync = \(getauxval\(AT_HWCAP2\) & \(1ul << 19\)\) != 0;", "qpc_self_sync = 0;"),
    ]
gen = SRC / "generated"
RT = SRC / "android/runtime"
if X86:
    h = (RT / "recomp_types.h").read_text()
    h = h.replace("#if defined(_MSC_VER) || !defined(__aarch64__)", "#if defined(_MSC_VER) || (!defined(__aarch64__) && !defined(__x86_64__))")
    h = re.sub(r"static inline uint64_t __rdtsc\(void\) \{.*?\n\}\n", "static inline uint64_t __rdtsc(void) { return __builtin_ia32_rdtsc(); }\n", h, count=1, flags=re.S)
    RT = BUILD / "patched/runtime"; RT.mkdir(parents=True, exist_ok=True)
    for f in (SRC / "android/runtime").iterdir(): shutil.copy(f, RT / f.name)
    (RT / "recomp_types.h").write_text(h)
common = ["-fno-strict-aliasing", "-fwrapv", "-fvisibility=hidden", "-fPIC", "-ffp-contract=off", "-fno-math-errno",
          "-g0", OPT, "-D_GNU_SOURCE", "-DRECOMP_X87_WINDOW", "-DUT3_LINUX_HOST",
          "-I" + str(WORK / "host"), "-I" + str(RT), "-I" + str(SRC / "android/host"),
          "-I" + str(gen), "-I" + str(SRC / "reference/mojoshader")]
if PS5:
    CC = os.environ["PS5_CC"]
    common += ["-include", str(WORK / "ps5/include/ps5_compat.h"), "-DUT3_PS5", "-DVOID_GUEST_BASE=0x1000000000ull"] + ["-I" + d for d in os.environ.get("PS5_INC", "").split(":") if d]
else:
    CC = "clang"
gen_flags = common + ["-w", "-DRECOMP_GENERATED_CODE"]

tasks = []
specs = {m["file"]: m for m in json.loads((SRC / "config/modules.json").read_text())["modules"]}
tasks.append((gen / "dispatch.c", common + ["-w", "-DRECOMP_GENERATED_CODE"]))
for name in re.findall(r'^\s*\{\s*"([^"]+)"', (gen / "modules.inc").read_text(), re.M):
    d = gen / specs[name]["name"]
    for rel in json.loads((d / "report.json").read_text())["sources"]:
        tasks.append((d / rel, gen_flags))

own = {p.name: p for p in (WORK / "host").glob("*.c")}
for p in sorted((SRC / "android/host").glob("*.c")):
    if p.name in SKIP_HOST: continue
    src = own.get(p.name, p)
    if p.name in PATCH or p.name in APPEND:       # textual fixes of upstream files, applied to a copy (nothing under /src is changed)
        text = src.read_text(encoding="utf-8", errors="replace")
        for a, b in PATCH.get(p.name, []): text = re.sub(a, b, text, flags=re.S)
        text += APPEND.get(p.name, "")
        src = BUILD / "patched" / p.name; src.parent.mkdir(parents=True, exist_ok=True); src.write_text(text)
    fl = common + ["-std=gnu11", "-w"]
    if p.name in SEPARATED_HOST_SOURCES: fl += ["-DRECOMP_GENERATED_CODE"]
    tasks.append((src, fl))
for p in own.values():
    if p.name not in {t[0].name for t in tasks}: tasks.append((p, common + ["-std=gnu11", "-w"]))
mojo = common + ["-w", "-DMOJOSHADER_FLIP_RENDERTARGET", "-DMOJOSHADER_DEPTH_CLIPPING", "-DSUPPORT_PROFILE_HLSL=0",
    "-DSUPPORT_PROFILE_ARB1=0", "-DSUPPORT_PROFILE_ARB1_NV=0", "-DSUPPORT_PROFILE_METAL=0", "-DSUPPORT_PROFILE_SPIRV=0",
    "-DSUPPORT_PROFILE_GLSPIRV=0", "-DSUPPORT_PROFILE_GLSL120=0"]
for n in MOJO_SOURCES: tasks.append((SRC / "reference/mojoshader" / n, mojo))
if ONLY: tasks = [t for t in tasks if ONLY in str(t[0])]

def obj_of(src):
    key = hashlib.md5(str(src).encode()).hexdigest()[:8]
    return BUILD / "obj" / f"{src.stem}-{key}.o"

def build(t):
    src, fl = t
    o = obj_of(src); o.parent.mkdir(parents=True, exist_ok=True)
    stamp = o.with_suffix(".flags")
    if o.exists() and stamp.exists() and stamp.read_text() == " ".join(fl) and o.stat().st_mtime > src.stat().st_mtime:
        return o, True
    r = subprocess.run([CC, *fl, "-c", str(src), "-o", str(o)], capture_output=True, text=True)
    if r.returncode: raise RuntimeError(f"FAILED {src}\n{r.stderr[-3000:]}")
    stamp.write_text(" ".join(fl)); return o, False

objs, cached, failed = [], 0, []
with ThreadPoolExecutor(JOBS) as ex:
    fs = [ex.submit(build, t) for t in tasks]
    for i, f in enumerate(as_completed(fs), 1):
        try: o, c = f.result()
        except Exception as e:
            if os.environ.get("KEEP_GOING") != "1":
                print(e, flush=True); [x.cancel() for x in fs]; sys.exit(1)
            failed.append(str(e)); continue
        objs.append(o); cached += c
        if i % 50 == 0 or i == len(tasks): print(f"compiled {i}/{len(tasks)} ({cached} cached)", flush=True)
if failed:
    print(f"{len(failed)} files failed:")
    for m in failed: print(m[:700])
    sys.exit(1)
if ONLY: sys.exit(0)
if PS5:
    lib = BUILD / "libut3.a"
    if lib.exists(): lib.unlink()
    (BUILD / "ar.rsp").write_text("\n".join(f'"{o}"' for o in sorted(objs)))
    sys.exit(subprocess.run([os.environ["PS5_AR"], "rcs", str(lib), "@" + str(BUILD / "ar.rsp")]).returncode)
(BUILD / "link.rsp").write_text("\n".join(f'"{o}"' for o in sorted(objs)))
cmd = ["clang", "-fuse-ld=lld", "@" + str(BUILD / "link.rsp"), "-o", str(BUILD / "ut3-host"),
       *["-Wl,--wrap=" + w for w in WRAPS], "-Wl,--allow-multiple-definition", "-Wl,--unresolved-symbols=report-all",
       "-lm", "-ldl", "-lpthread", "-lEGL", "-lGLESv2", "-lopenal", "-lz"]
sys.exit(subprocess.run(cmd).returncode)
