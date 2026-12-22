// UT3 on the console: opens the display, starts the game on a thread with a large stack, polls the pad.
// Paths: game files = /app0/game (read-only title folder), writable data = /data/UT3 (logs, profile, caches).
#include <cstdio>
#include <initializer_list>
#include <cstdlib>
#include <cstring>
#include <string>
#include <pthread.h>
#include <unistd.h>
#include <sys/stat.h>
#include <fcntl.h>

#include "glesvk.h"
#include "glesvk_ps5.h"
#include "ps5_pad.h"

extern "C" {
int ut3_game_main(const char *game, const char *data, int selftest);   // main.c of the host layer
void ut3_pad_frame(int present, unsigned buttons, unsigned lt, unsigned rt, int lx, int ly, int rx, int ry);  // host/ut3_padmenu.c
int sceKernelUsleep(unsigned microseconds);
int sceKernelAvailableFlexibleMemorySize(size_t *size);
}

// The window hooks the host asks for (void_android_window*) are in ps5/dxvk/ps5_dxvk_glue.cpp; this flag picks the renderer.
extern "C" int g_ut3_dxvk;
extern "C" int ut3_panel_pad(int l3, int r3);
extern "C" void ut3_pc_prefetch(void);   // ps5_dxvk_glue.cpp: reads the saved pipeline cache while the game starts

// Earliest static-initialiser slot: leaves data/early.txt, then starts a watchdog thread that appends a heartbeat every
// 5 s (which stage the program is in) and, while main() has not been reached, samples where the main thread is stuck
// (instruction pointer and code addresses on its stack) so a hang before main() can be located.
#include <signal.h>
#include <sys/ucontext.h>
#include <time.h>
#include <sys/time.h>
static volatile int g_stage = 0;      // 0 static initialisers, 1 in main, 2 log open, 3 display open, 4 game thread started
static pthread_t g_main_thread;
static int g_trace_fd = -1;

static void tracef(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void tracef(const char *fmt, ...) {
    if (g_trace_fd < 0) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n > 0) write(g_trace_fd, buf, n < (int)sizeof buf ? n : (int)sizeof buf - 1);
}

static volatile int g_ticks = 0;
static pthread_t g_game_thread;
static volatile int g_game_started = 0;
static volatile unsigned long g_game_stack_top = 0;   // highest stack address worth scanning on the game thread

static void dump_position(const char *who, void *ctx) {
    ucontext_t *uc = static_cast<ucontext_t *>(ctx);
    const unsigned long rip = uc->uc_mcontext.mc_rip, rsp = uc->uc_mcontext.mc_rsp;
    tracef("  %s rip=%lx rsp=%lx rbp=%lx\n", who, rip, rsp, (unsigned long)uc->uc_mcontext.mc_rbp);
    const unsigned long *sp = reinterpret_cast<const unsigned long *>(rsp);
    int shown = 0;
    // Never read past the thread's stack: the game thread's top is known; on any other thread, only the 16 KiB page in use.
    const unsigned long top = g_game_stack_top && rsp < g_game_stack_top && rsp > g_game_stack_top - (64ul << 20)
                                  ? g_game_stack_top : (rsp | 0x3ffful) + 1;
    for (int i = 0; i < 8192 && shown < 40; ++i) {
        if (reinterpret_cast<unsigned long>(sp + i) + 8 > top) break;
        const unsigned long v = sp[i];
        if (v > 0x400000ul && v < 0x14000000ul) { tracef("  stack+%d: %lx\n", i * 8, v); ++shown; }
    }
}

static char g_log_src[512], g_log_dst[512];
static void copy_game_log() {
    if (!g_log_src[0]) return;
    if (FILE *in = std::fopen(g_log_src, "rb")) {
        char tmp[560];
        std::snprintf(tmp, sizeof tmp, "%s.tmp", g_log_dst);
        if (FILE *out = std::fopen(tmp, "wb")) {
            char buf[8192]; size_t k, total = 0;
            while ((k = std::fread(buf, 1, sizeof buf, in)) > 0) { std::fwrite(buf, 1, k, out); total += k; }
            std::fclose(out);
            if (total) std::rename(tmp, g_log_dst);   // never replace a good copy by an empty or half-written one
        }
        std::fclose(in);
    }
}


// Crash recorder, installed on the first timer tick (after the game has installed its own fault handlers): writes the
// signal, fault address and position to early.txt, then hands the signal on to whatever handler was there before.
static struct sigaction g_old_action[32];
static volatile int g_crash_reports = 0;
static void crash_handler(int sig, siginfo_t *si, void *ctx) {
    copy_game_log();
    if (g_crash_reports++ < 3) {
        tracef("CRASH signal %d code %d addr %p (stage %d)\n", sig, si ? si->si_code : -1, si ? si->si_addr : nullptr, g_stage);
        dump_position("crash", ctx);
        std::fflush(stderr);
    }
    struct sigaction *old = &g_old_action[sig & 31];
    if ((old->sa_flags & SA_SIGINFO) && old->sa_sigaction) { old->sa_sigaction(sig, si, ctx); return; }
    if (old->sa_handler != SIG_DFL && old->sa_handler != SIG_IGN) { old->sa_handler(sig); return; }
    signal(sig, SIG_DFL);   // nobody else handles it: the fault repeats and the console reports it
}
static void exit_note() { copy_game_log(); tracef("EXIT: process is exiting normally (atexit)\n"); }
static void install_crash_recorder() {
    static bool once = false;
    if (!once) { once = true; std::atexit(exit_note); }
    for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) {
        struct sigaction cur = {};
        sigaction(sig, nullptr, &cur);
        if ((cur.sa_flags & SA_SIGINFO) && cur.sa_sigaction == crash_handler) continue;   // already ours
        struct sigaction sa = {};
        sa.sa_sigaction = crash_handler;
        sa.sa_flags = SA_SIGINFO | SA_NODEFER;
        sigaction(sig, &sa, &g_old_action[sig & 31]);
    }
}

static void sample_handler(int, siginfo_t *, void *ctx) {
    ++g_ticks;
    if (g_ticks == 1) install_crash_recorder();   // (re-installs in front of handlers the game added meanwhile)
    size_t flex = 0; sceKernelAvailableFlexibleMemorySize(&flex);
    tracef("t=%ds stage=%d flexible-free=%zu MiB\n", g_ticks * 5, g_stage, flex >> 20);
    if (g_stage == 0 && g_ticks % 2 == 0) dump_position("main", ctx);
    if (g_stage == 4) {   // main() is long past: no more signals into a running game
        struct itimerval off = {};
        setitimer(ITIMER_REAL, &off, nullptr);
    }
}

__attribute__((constructor(101))) static void early_marker() {
    for (const char *path : {"/app0/data/early.txt", "/data/UT3-early.txt"}) {
        const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) { g_trace_fd = fd; break; }
    }
    tracef("static initialisers started (load address of early_marker: %p)\n", (void *)&early_marker);
    struct sigaction sa = {};
    sa.sa_sigaction = sample_handler;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGALRM, &sa, nullptr);
    struct itimerval it = {{5, 0}, {5, 0}};
    setitimer(ITIMER_REAL, &it, nullptr);
    tracef("timer armed\n");
    install_crash_recorder();   // at once, so an early crash leaves a trace; again on the first tick, after the game has set its own handlers
}

namespace {
const char *kGame = "/app0/game";
const char *kData = "/app0/data";   // inside the title folder (writable like the other ports); falls back to /data/UT3

void *pad_thread(void *) {
    // XInput layout: DPAD 1,2,4,8 = up,down,left,right; START 0x10; BACK 0x20; LS 0x40; RS 0x80; LB 0x100; RB 0x200; A 0x1000; B 0x2000; X 0x4000; Y 0x8000
    for (;;) {
        const ps5pad::State s = ps5pad::read();
        unsigned b = 0;
        using namespace ps5pad;
        if (s.buttons & UP) b |= 0x1;
        if (s.buttons & DOWN) b |= 0x2;
        if (s.buttons & LEFT) b |= 0x4;
        if (s.buttons & RIGHT) b |= 0x8;
        if (s.buttons & OPTIONS) b |= 0x10;
        if (s.buttons & TOUCHPAD) b |= 0x20;
        if (s.buttons & L3) b |= 0x40;
        if (s.buttons & R3) b |= 0x80;
        if (s.buttons & L1) b |= 0x100;
        if (s.buttons & R1) b |= 0x200;
        if (s.buttons & CROSS) b |= 0x1000;
        if (s.buttons & CIRCLE) b |= 0x2000;
        if (s.buttons & SQUARE) b |= 0x4000;
        if (s.buttons & TRIANGLE) b |= 0x8000;
        if (ut3_panel_pad((b & 0x40) != 0, (b & 0x80) != 0)) b &= ~0xC0u;   // both: the performance panel, not the game's
        auto axis = [](float v) { return int(v * 32767.0f); };
        ut3_pad_frame(s.connected, b, unsigned(s.l2 * 255), unsigned(s.r2 * 255), axis(s.left_x), -axis(s.left_y), axis(s.right_x), -axis(s.right_y));
        sceKernelUsleep(4000);
    }
    return nullptr;
}

// The log goes through a 64 KiB buffer (a write per line was far too slow on the title folder); this thread empties it
// every second so a crash or force-close loses at most the last moment.
void *flush_thread(void *) {
    for (;;) {
        sleep(1);
        std::fflush(stderr);
    }
    return nullptr;
}

// The game writes its own log (why it fails) under <data>/Documents/My Games/Unreal Tournament 3/UTGame/Logs/. Copy it to
// <data>/ut3-game-Launch.log every 20 seconds when it grew (and on a crash or exit), so it survives a crash and sits next to ut3.log.
void *game_log_thread(void *) {
    std::snprintf(g_log_src, sizeof g_log_src, "%s/Documents/My Games/Unreal Tournament 3/UTGame/Logs/Launch.log", kData);
    std::snprintf(g_log_dst, sizeof g_log_dst, "%s/ut3-game-Launch.log", kData);
    for (;;) {
        sleep(20);
        struct stat st;
        static off_t last = -1;
        if (stat(g_log_src, &st) == 0 && st.st_size != last) { last = st.st_size; copy_game_log(); }
    }
    return nullptr;
}

}  // namespace

extern "C" int sceSystemServiceLoadExec(const char *path, char *const argv[]);

// The guest's ExitProcess ends here (void_process_exit). Ending the process from inside makes the console report an error;
// asking the system to close the title is how a game quits (as UT2004-PS5, DiRT3-PS5): it ends the process itself.
extern "C" void ut3_ps5_quit(int code);
extern "C" void ut3_ps5_quit(int code) {
    std::fprintf(stderr, "[ps5] the game exited (%d): asking the system to close the title\n", code);
    copy_game_log();
    std::fflush(nullptr);
    sceKernelUsleep(500 * 1000);
    const int rc = sceSystemServiceLoadExec("exit", nullptr);
    std::fprintf(stderr, "[ps5] the system did not close the title: %d\n", rc);
    std::fflush(nullptr);
    sceKernelUsleep(1500 * 1000);
}


// ---- A sampling profiler for the game thread ----
// A helper thread signals the game thread every 2 ms; the handler notes the instruction pointer and the innermost call site
// on the stack with the time. Samples of the start-up are reported by the second at the first presented frame; later the
// samples of slow frames (over 120 ms) are added up and reported every 20 s of such frames. Look the addresses up (they
// are offsets from the program's start, "base" gives the one of ut3_game_main) with llvm-symbolizer in the linked elf.
// On when <data>/profile exists.
#include <map>
#include <array>
#include <vector>
#include <algorithm>
namespace prof {
struct Sample { double t; unsigned long rip, caller; };
constexpr int kMax = 1 << 16;
Sample g_ring[kMax];
volatile unsigned g_head = 0;   // written by the signal handler
unsigned g_tail = 0;
pthread_t g_target;
volatile int g_on = 0;
double now() { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6; }
void on_signal(int, siginfo_t *, void *ctx) {
    const ucontext_t *uc = static_cast<const ucontext_t *>(ctx);
    const unsigned i = g_head;
    if (!uc || i - g_tail >= kMax) return;
    Sample &s = g_ring[i % kMax];
    s.t = now();
    s.rip = (unsigned long)uc->uc_mcontext.mc_rip;
    unsigned long caller = 0;   // (no stack walking: a read past the stack in a handler would fault)
    s.caller = caller;
    g_head = i + 1;
}
void *sampler(void *) {
    for (;;) { usleep(2000); pthread_kill(g_target, SIGUSR2); }
    return nullptr;
}
typedef std::map<std::array<unsigned long, 2>, int> Histogram;
unsigned long base() { return 0; }
void print(const char *title, const Histogram &h, int top) {
    std::vector<std::pair<int, std::array<unsigned long, 2>>> v;
    int total = 0;
    for (const auto &e : h) { v.push_back({e.second, e.first}); total += e.second; }
    std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    std::fprintf(stderr, "[prof] %s: %d samples (2 ms each), base %lx = ut3_game_main %lx\n", title, total, base(),
                 (unsigned long)&ut3_game_main - base());
    for (int i = 0; i < top && i < (int)v.size(); i++)
        std::fprintf(stderr, "[prof]   %5d  at +%lx  from +%lx\n", v[i].first, v[i].second[0] << 4, v[i].second[1] ? v[i].second[1] - base() : 0ul);
}
Histogram g_start[40];
double g_t0 = 0;
bool g_started_report = false;
Histogram g_hitch;
double g_hitch_ms = 0, g_hitch_frames = 0;
}  // namespace prof

extern "C" void ut3_prof_start(void) {
    struct stat st;
    char path[256];
    std::snprintf(path, sizeof path, "%s/profile", kData);   // only when asked: the signals disturb the game
    if (stat(path, &st) != 0) return;
    prof::g_target = pthread_self();
    prof::g_t0 = prof::now();
    struct sigaction sa = {};
    sa.sa_sigaction = prof::on_signal;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGUSR2, &sa, nullptr);
    pthread_t t;
    pthread_create(&t, nullptr, prof::sampler, nullptr);
    pthread_detach(t);
    prof::g_on = 1;
}

// From the frame hook (the game thread), once per presented frame; frame_ms = the time since the previous one.
extern "C" void ut3_prof_frame(double frame_ms) {
    using namespace prof;
    if (!g_on) return;
    const double t_end = now();
    const double t_begin = t_end - frame_ms;
    const unsigned head = g_head;
    for (; g_tail != head; g_tail++) {
        const Sample &s = g_ring[g_tail % kMax];
        if (!g_started_report) {
            const int sec = (int)((s.t - g_t0) / 1000.0);
            if (sec >= 0 && sec < 40) g_start[sec][{s.rip >> 4, s.caller}]++;
        } else if (frame_ms > 120.0 && s.t >= t_begin) {
            g_hitch[{s.rip >> 4, s.caller}]++;
        }
    }
    if (!g_started_report) {
        g_started_report = true;
        const int last = std::min(39, (int)((t_end - g_t0) / 1000.0));
        for (int sec = 0; sec <= last; sec++) {
            char title[64];
            std::snprintf(title, sizeof title, "start-up second %d", sec);
            print(title, g_start[sec], 6);
        }
        return;
    }
    if (frame_ms > 120.0) { g_hitch_ms += frame_ms; g_hitch_frames += 1; }
    if (g_hitch_ms > 20000.0) {
        char title[96];
        std::snprintf(title, sizeof title, "slow frames: %.0f ms in %.0f frames", g_hitch_ms, g_hitch_frames);
        print(title, g_hitch, 40);
        g_hitch.clear();
        g_hitch_ms = g_hitch_frames = 0;
    }
}

namespace {
void *game_thread(void *) {
    ut3_prof_start();
    ut3_pc_prefetch();
    char here;
    g_game_stack_top = reinterpret_cast<unsigned long>(&here) & ~7ul;
    // The host's built-in command line is a bring-up map. Same as the Android port's front-end start: the UTFrontEnd map is
    // the main menu (add -nostartupmovies to skip the intro videos).
    // data/cmdline.txt (first line, arguments after the exe name) overrides it for testing.
    {
        char line[512] = "";
        char path[256];
        std::snprintf(path, sizeof path, "%s/cmdline.txt", kData);
        if (FILE *f = std::fopen(path, "r")) {
            if (!std::fgets(line, sizeof line, f)) line[0] = 0;
            std::fclose(f);
        }
        size_t n = std::strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
        char full[640];
        // 4K unless the player chose another resolution in the settings (kept in UTEngine.ini, [SystemSettings]). Once, the
        // file of an earlier build (1080p then) is moved to 4K too; the marker keeps later choices.
        int res_x = 3840, res_y = 2160;
        {
            char ini[400], mark[300];
            std::snprintf(ini, sizeof ini, "%s/Documents/My Games/Unreal Tournament 3/UTGame/Config/UTEngine.ini", kData);
            std::snprintf(mark, sizeof mark, "%s/default-4k", kData);
            struct stat st;
            const bool move = stat(mark, &st) != 0;
            std::string text;
            bool changed = false, section = false;
            if (FILE *f = std::fopen(ini, "rb")) {
                char row[2048];
                int x = 0, y = 0;
                while (std::fgets(row, sizeof row, f)) {
                    int v;
                    if (row[0] == '[') section = !std::strncmp(row, "[SystemSettings]", 16);
                    const bool is_x = section && std::sscanf(row, "ResX=%d", &v) == 1;
                    const bool is_y = section && !is_x && std::sscanf(row, "ResY=%d", &v) == 1;
                    if (is_x) x = v;
                    if (is_y) y = v;
                    if (move && (is_x || is_y)) {
                        const char *end = std::strchr(row, '\r') ? "\r\n" : "\n";
                        text += (is_x ? "ResX=3840" : "ResY=2160");
                        text += end;
                        changed = true;
                    } else {
                        text += row;
                    }
                }
                std::fclose(f);
                if (!move && x >= 640 && x <= 5120 && y >= 360 && y <= 2880) { res_x = x; res_y = y; }
            }
            bool moved = true;
            if (changed) {
                const std::string tmp = std::string(ini) + ".tmp";
                FILE *w = std::fopen(tmp.c_str(), "wb");
                moved = w && std::fwrite(text.data(), 1, text.size(), w) == text.size();
                if (w && std::fclose(w)) moved = false;
                if (moved) moved = !std::rename(tmp.c_str(), ini);
            }
            if (move && moved)
                if (FILE *m = std::fopen(mark, "wb")) std::fclose(m);
        }
        char standard[160];
        std::snprintf(standard, sizeof standard, "UTFrontEnd -nosplash -nostartupmovies -onethread -ResX=%d -ResY=%d", res_x, res_y);
        std::snprintf(full, sizeof full, "\"C:\\Games\\UT3\\Binaries\\UT3.exe\" %s", line[0] ? line : standard);
        setenv("UT3_COMMAND_LINE", full, 1);
        std::fprintf(stderr, "[ps5] game command line: %s\n", full);
    }
    int rc = ut3_game_main(kGame, kData, 0);
    // Keep the game's own log (why it quit) beside ours: <data>/ut3-game.log.
    {
        const char *names[] = {"UTGame/Logs/UT3.log", "UTGame/Logs/Launch.log", "UTGame/Logs/UTGame.log"};
        for (const char *n : names) {
            char src[512], dst[512];
            std::snprintf(src, sizeof src, "%s/%s", kGame, n);
            std::snprintf(dst, sizeof dst, "%s/ut3-game-%s", kData, std::strrchr(n, '/') + 1);
            if (FILE *in = std::fopen(src, "rb")) {
                if (FILE *out = std::fopen(dst, "wb")) {
                    char buf[8192]; size_t k;
                    while ((k = std::fread(buf, 1, sizeof buf, in)) > 0) std::fwrite(buf, 1, k, out);
                    std::fclose(out);
                }
                std::fclose(in);
            }
        }
    }
    std::fprintf(stderr, "[ps5] game returned %d\n", rc);
    ut3_ps5_quit(rc);
    return nullptr;
}
}  // namespace

// Same approach as the UT99/UT2004 launchers: a folder counts as writable when a probe file can really be created in it
// (creating the folder first, since an empty data folder is not always copied to the console).
static bool writable(const char *dir) {
    char probe[300];
    mkdir(dir, 0775);
    std::snprintf(probe, sizeof probe, "%s/.write-test", dir);
    FILE *f = std::fopen(probe, "w");
    if (!f) return false;
    std::fclose(f);
    std::remove(probe);
    return true;
}

int main() {
    g_stage = 1;
    // One log for everything (this glue, the host layer, the game's own output): <data>/ut3.log, previous run kept as ut3.prev.log.
    char log[300], prev[300];
    mkdir("/data", 0775);
    for (const char *dir : {"/app0/data", "/data/UT3", "/data"}) {
        if (!writable(dir)) continue;
        kData = dir;
        break;
    }
    std::snprintf(log, sizeof log, "%s/ut3.log", kData);
    std::snprintf(prev, sizeof prev, "%s/ut3.prev.log", kData);
    std::rename(log, prev);
    if (!std::freopen(log, "a", stderr)) return 2;
    std::setvbuf(stderr, nullptr, _IOFBF, 1 << 16);   // a write per line is slow on the title folder: flush_thread empties it every second, the crash recorder at once
    if (std::freopen(log, "a", stdout)) std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::fprintf(stderr, "[ps5] main: data dir %s, game dir %s\n", kData, kGame);
    if (access("/app0/game/Binaries", R_OK) != 0)
        std::fprintf(stderr, "[ps5] WARNING: /app0/game is not readable (game files not copied?)\n");
    g_stage = 2;
    setenv("ALSOFT_DRIVERS", "null", 1);   // OpenAL Soft's Null backend is the one that feeds sceAudioOut (UT2004-PS5's patch)
    // Renderer: DXVK (D3D9 on Vulkan, the default) or the GLES-on-Vulkan layer; <data>/renderer.txt holds "gles" or "dxvk".
    {
        char path[300], word[32] = "dxvk";
        std::snprintf(path, sizeof path, "%s/renderer.txt", kData);
        if (FILE *f = std::fopen(path, "r")) {
            if (std::fscanf(f, "%31s", word) != 1) std::strcpy(word, "dxvk");
            std::fclose(f);
        }
        g_ut3_dxvk = std::strcmp(word, "gles") != 0;
        std::fprintf(stderr, "[ps5] renderer: %s\n", g_ut3_dxvk ? "dxvk" : "gles");
        if (g_ut3_dxvk) {
            setenv("UT3_RENDERER", "dxvk", 1);
            {
                // Little is logged unless <data>/verbose-log exists
                char verbose[300];
                std::snprintf(verbose, sizeof verbose, "%s/verbose-log", kData);
                const bool all = access(verbose, F_OK) == 0;
                if (all) setenv("UT3_VERBOSE_LOG", "1", 1);
                setenv("DXVK_LOG_LEVEL", all ? "info" : "warn", 0);
            }
            setenv("SDL_VIDEODRIVER", "dummy", 1);   // DXVK's SDL3 window layer: the console has no window system, only the display plane
            // As DiRT3-PS5: a writable shader cache, and four shader compilers (DXVK would start one per CPU thread).
            {
                char cache[300];
                std::snprintf(cache, sizeof cache, "%s/dxvk-cache", kData);
                mkdir(cache, 0775);
                setenv("DXVK_SHADER_CACHE_PATH", cache, 0);
                char pipeline[320];
                std::snprintf(pipeline, sizeof pipeline, "%s/ut3.pipeline-cache", cache);
                setenv("UT3_PIPELINE_CACHE", pipeline, 0);
                // The driver's own disk cache writes files into the title folder while the game runs, where file
                // operations are slow; what it would keep is in the pipeline cache above
                setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
                setenv("DXVK_SHADER_CACHE_NAME", "ut3", 0);
                setenv("DXVK_SHADER_CACHE_THREADS", "4", 0);
                setenv("DXVK_CONFIG", "dxvk.numCompilerThreads = 8; d3d9.samplerAnisotropy = 16; ", 0);   // 5 of them take the cache build's library compiles; 3 stay for draws
            }
            {   // <data>/cachebuild.txt holding "off" turns the main menu's shader cache build off
                char path[300], word[16] = "";
                std::snprintf(path, sizeof path, "%s/cachebuild.txt", kData);
                if (FILE *f = std::fopen(path, "r")) { if (std::fscanf(f, "%15s", word) != 1) word[0] = 0; std::fclose(f); }
                if (!std::strcmp(word, "off")) setenv("UT3_CACHE_BUILD", "off", 1);
            }
            setenv("UT3_DXVK_QUERY_WAIT_US", "50", 0);   // a query that is not ready: sleep between polls, so the GPU's threads get the core
            setenv("UT3_RENDER_WIDTH", "1920", 0);
            setenv("UT3_RENDER_HEIGHT", "1080", 0);
        }
    }
    if (!g_ut3_dxvk) {
        std::fputs("[ps5] opening display\n", stderr);
        if (!glesvk_ps5_open(1080)) {
            std::fputs("[ps5] no display\n", stderr);
            return 1;
        }
        glesvk_SetWindowSize(1920, 1080);
    }
    g_stage = 3;
    std::fputs("[ps5] display open\n", stderr);
    pthread_t flusher;
    pthread_create(&flusher, nullptr, flush_thread, nullptr);
    pthread_t glog;
    pthread_create(&glog, nullptr, game_log_thread, nullptr);
    pthread_t pad;
    pthread_create(&pad, nullptr, pad_thread, nullptr);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64u << 20);
    pthread_t game;
    pthread_create(&game, &attr, game_thread, nullptr);
    g_game_thread = game;
    g_game_started = 1;
    g_stage = 4;
    std::fputs("[ps5] game thread started\n", stderr);
    pthread_join(game, nullptr);
    return 0;
}
