/* Port tweaks, on every build: called first thing from void_loading_init (tools/build_host.py patches loading.c). */
#include "host.h"
#include <stdint.h>
uint64_t void_perf_now_ns(void);
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Steam build, UOnlineSubsystemGameSpy::execIsKeyValid(FFrame &stack, void *result). On Windows the Steam client supplies
 * the CD key; there is no Steam client here, so the front end stops on a key prompt. The local check answers yes: the
 * prompt is not shown. No key is made or stored, and anything that needs a real key online still lacks one. */
#define IS_KEY_VALID_VA 0x011FFBB0u
static void_fn is_key_valid_original;
static void is_key_valid(void)
{
    uint32_t result = MEM32(g_esp + 8);      /* [esp] return address, [esp+4] stack frame, [esp+8] result */
    is_key_valid_original();                 /* steps the script past the call */
    static int said;
    if (!said) { said = 1; void_log("[tweaks] IsKeyValid: answered yes (the key prompt is skipped)"); }
    if (result && void_vm_writable(result, 4)) MEM32(result) = 1;
}

/* The vendor logos leave the start-up movie list of the profile's UTEngine.ini (the game writes that file from its
 * DefaultEngine.ini at the first start, so a fresh profile shows them once). */
static void trim_startup_movies(void)
{
    static const char *const drop[] = { "StartupMovies=Nvidia_PC", "StartupMovies=Intel_Duo_Logo" };
    static const char copyright[] = "SkippableMovies=Copyright_PC\r\n";      /* a button may skip the copyright video too */
    char path[1200], tmp[1216];
    snprintf(path, sizeof path, "%s/Documents/My Games/Unreal Tournament 3/UTGame/Config/UTEngine.ini", void_data_dir());
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *in = size > 0 && size < (4 << 20) ? (char *)malloc((size_t)size + 1) : NULL, *out = in ? (char *)malloc((size_t)size + 1 + sizeof copyright) : NULL;
    int ok = out && fread(in, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    size_t n = 0;
    int dropped = 0;
    if (ok && size > 2 && (unsigned char)in[0] < 0x80) {      /* ANSI, as the game writes it */
        in[size] = 0;
        int add = !strstr(in, "SkippableMovies=Copyright_PC");
        for (char *line = in; *line;) {
            char *end = strchr(line, '\n');
            size_t length = end ? (size_t)(end - line) + 1 : strlen(line), k = length;
            while (k && (line[k - 1] == '\n' || line[k - 1] == '\r' || line[k - 1] == ' ')) --k;
            int skip = 0;
            for (unsigned i = 0; i < sizeof drop / sizeof *drop; ++i) skip |= k == strlen(drop[i]) && !strncasecmp(line, drop[i], k);
            if (skip) ++dropped;
            else { memcpy(out + n, line, length); n += length; }
            if (add && k == 17 && !strncasecmp(line, "[FullScreenMovie]", 17)) { memcpy(out + n, copyright, sizeof copyright - 1); n += sizeof copyright - 1; add = 0; ++dropped; }
            line += length;
        }
    }
    if (dropped) {
        snprintf(tmp, sizeof tmp, "%s.tmp", path);
        FILE *w = fopen(tmp, "wb");
        int good = w && fwrite(out, 1, n, w) == n;
        if (w && fclose(w)) good = 0;
        if (good) good = !rename(tmp, path);
        void_log("[tweaks] start-up movies: %d lines %s", dropped, good ? "changed" : "NOT changed (write failed)");
    }
    free(in);
    free(out);
}

/* FConfigCacheIni::Flush(BOOL Read, const TCHAR *Filename) (thiscall, ret 8). Opening the menu saves UTInput.ini more than
 * 60 times in a row, 58 KB each, which takes half a minute on the console's title folder. A save without a re-read is put
 * off: the files stay marked dirty in memory, and all of them are written once no save was asked for during 1.5 s (5 s at
 * the latest), from the message pump. A flush that re-reads, or the one at exit (the cache's own Flush(1)), runs at once. */
#define CONFIG_FLUSH_VA 0x00BBE840u
/* A save stalls the game for 0.3 to 4 s on the console: wait until the player has left the settings alone for a while
 * (quitting from the game saves at once). */
#define SAVE_QUIET_NS 10000000000ull
#define SAVE_LATEST_NS 90000000000ull
static void_fn config_flush_original;
static uint64_t save_first, save_last;      /* 0: nothing waiting */
static uint32_t save_cache, save_thread, saves_merged;
static int save_running;
static void config_flush(void)
{
    if (save_running || MEM32(g_esp + 4)) {
        if (!save_running) save_first = 0;   /* writes everything dirty when Filename is NULL; a named one re-reads its file */
        if (!save_running && MEM32(g_esp + 8)) save_first = save_cache ? void_perf_now_ns() : 0;   /* others may still be dirty */
        config_flush_original();
        return;
    }
    save_last = void_perf_now_ns();
    if (!save_first) save_first = save_last;
    save_cache = g_ecx;
    save_thread = void_thread_id();
    ++saves_merged;
    g_eax = 0;
    g_esp += 12;                             /* RET 8 */
}

/* The message pump, machine owned, on any thread that pumps. The files take up to seconds to write on the console: never while
 * a level loads or during play, where the save waits for the next menu (or the one at exit). */
int void_loading_movie_playing(void);
int ut3_padmenu_in_menu(void);
void ut3_tweaks_pump(void)
{
    if (!save_first || save_running || save_thread != void_thread_id()) return;
    if (void_loading_movie_playing() || !ut3_padmenu_in_menu()) return;
    uint64_t now = void_perf_now_ns();
    if (now - save_last < SAVE_QUIET_NS && now - save_first < SAVE_LATEST_NS) return;
    uint32_t eax = g_eax, ecx = g_ecx, edx = g_edx, error = void_get_last_error(), args[2] = { 0, 0 };
    save_running = 1;
    void_call_guest_this(CONFIG_FLUSH_VA, save_cache, 2, args);
    save_running = 0;
    void_log("[tweaks] settings saved: %u saves merged into one, %.0f ms", saves_merged, (double)(void_perf_now_ns() - now) / 1e6);
    save_first = 0;
    saves_merged = 0;
    g_eax = eax; g_ecx = ecx; g_edx = edx;
    void_set_last_error(error);
}

void ut3_tweaks_init(void)
{
    static int done;
    if (done) return;
    done = 1;
    trim_startup_movies();
    config_flush_original = void_dispatch_find(CONFIG_FLUSH_VA);
    if (config_flush_original && MEM32(0x019843F4u) == CONFIG_FLUSH_VA) void_dispatch_add(CONFIG_FLUSH_VA, config_flush);
    else void_log("[tweaks] the settings flush is not as expected: saves are not merged");
    is_key_valid_original = void_dispatch_find(IS_KEY_VALID_VA);
    if (is_key_valid_original) void_dispatch_add(IS_KEY_VALID_VA, is_key_valid);
    else void_log("[tweaks] IsKeyValid is not lifted: the key prompt stays");
}
