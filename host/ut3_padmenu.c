/* The pad in menus, as in the UT99 and UT2004 ports: either stick moves the mouse pointer, Cross or R2 clicks, Circle and
 * Options are Escape, Square is Enter, the d-pad the arrow keys, L1/R1 Page Up/Down. During play the pad reaches the game
 * as it is. While a video plays, Cross, Circle or Options skip it. */
#include "host.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int ut3_pad_game(int present, unsigned buttons, unsigned lt, unsigned rt, int lx, int ly, int rx, int ry);   /* input.c (build_host.py) */
void ut3_movie_skip_request(void);                                                                              /* input.c (build_host.py) */
int ut3_ui_state(int *x, int *y);                                                                              /* touch_game.c (build_host.py) */
int void_loading_movie_playing(void);
void void_input_mouse_move(int dx, int dy);
void void_input_mouse_button(int button, int down);
void void_input_key(uint32_t vk, int down);
void void_input_cursor(uint32_t *x, uint32_t *y);
void void_input_screen_size(int *w, int *h);
uint64_t void_perf_now_ns(void);

static int in_menu, ui_x, ui_y;         /* written by the game thread */

/* 1 while a menu with a pointer is open. */
int ut3_padmenu_in_menu(void) { return __atomic_load_n(&in_menu, __ATOMIC_ACQUIRE); }

/* The message pump, machine owned. */
void ut3_padmenu_pump(void)
{
    int x = -1, y = -1, menu = ut3_ui_state(&x, &y);
    if (menu < 0) return;
    __atomic_store_n(&ui_x, x, __ATOMIC_RELAXED);
    __atomic_store_n(&ui_y, y, __ATOMIC_RELAXED);
    if (menu != __atomic_exchange_n(&in_menu, menu, __ATOMIC_ACQ_REL)) void_log("[padmenu] %s", menu ? "menu: the sticks move the pointer" : "play: the pad goes to the game");
}

enum { P_UP = 1, P_DOWN = 2, P_LEFT = 4, P_RIGHT = 8, P_START = 0x10, P_LB = 0x100, P_RB = 0x200, P_A = 0x1000, P_B = 0x2000, P_X = 0x4000, P_R2 = 0x10000 };
static const struct { unsigned bit; int vk; } keys[] = {
    { P_UP, 0x26 }, { P_DOWN, 0x28 }, { P_LEFT, 0x25 }, { P_RIGHT, 0x27 }, { P_START, 0x1B }, { P_B, 0x1B },
    { P_X, 0x0D }, { P_LB, 0x21 }, { P_RB, 0x22 }, { P_A, -1 }, { P_R2, -1 },
};

/* One pad thread calls this every few milliseconds. The sticks are XInput's: -32768..32767, up positive. */
void ut3_pad_frame(int present, unsigned buttons, unsigned lt, unsigned rt, int lx, int ly, int rx, int ry)
{
    static unsigned before, ignored, sent;     /* ignored: held since before the menu opened or closed */
    static int was_menu;
    static uint64_t moved;
    static float left_x, left_y;
    int menu = __atomic_load_n(&in_menu, __ATOMIC_ACQUIRE);
    if (!present) { buttons = lt = rt = 0; lx = ly = rx = ry = 0; }
    unsigned b = buttons | (rt > 96 ? P_R2 : 0);
    if (void_loading_movie_playing() && (b & ~before & (P_A | P_B | P_START))) {
        ut3_movie_skip_request();
        ignored |= b & (P_A | P_B | P_START);   /* that press is the video's alone */
    }
    before = b;
    if (menu != was_menu) { ignored |= b; was_menu = menu; left_x = left_y = 0; moved = 0; }
    ignored &= b;
    unsigned want = menu ? b & ~ignored : 0;
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; ++i) {
        unsigned bit = keys[i].bit;
        if (!((want ^ sent) & bit)) continue;
        int down = (want & bit) != 0;
        sent ^= bit;
        /* Two buttons on one key: it is up once neither is held. */
        int other = 0;
        for (unsigned j = 0; j < sizeof keys / sizeof *keys; ++j) other |= j != i && keys[j].vk == keys[i].vk && (sent & keys[j].bit);
        if (other) continue;
        if (keys[i].vk < 0) void_input_mouse_button(0, down);
        else void_input_key((uint32_t)keys[i].vk, down);
    }
    if (!menu) {
        unsigned hidden = ignored & 0xFFFFu;
        ut3_pad_game(present, buttons & ~hidden, lt, (ignored & P_R2) ? 0 : rt, lx, ly, rx, ry);
        return;
    }
    ut3_pad_game(0, 0, 0, 0, 0, 0, 0, 0);       /* a connected pad would switch the menus to their console look */
    uint64_t now = void_perf_now_ns();
    if (!moved) moved = now;
    if (now - moved < 15000000ull) return;
    float dt = (float)(now - moved) * 1e-9f;
    moved = now;
    if (dt > 0.1f) dt = 0.1f;
    float x = (float)lx, y = (float)ly;
    if (hypotf((float)rx, (float)ry) > hypotf(x, y)) { x = (float)rx; y = (float)ry; }
    float length = hypotf(x, y) / 32767.0f;
    if (length <= 0.2f) return;
    /* As UT2004: quadratic past the dead zone, at full tilt the screen's height in a second. */
    float speed = fminf((length - 0.2f) / 0.8f, 1.0f);
    int w, h;
    void_input_screen_size(&w, &h);
    speed = speed * speed * 1.02f * (float)h * dt / (length * 32767.0f);
    left_x += x * speed;
    left_y -= y * speed;
    int dx = (int)left_x, dy = (int)left_y;
    left_x -= (float)dx;
    left_y -= (float)dy;
    if (dx || dy) {
        uint32_t px, py;
        static int edges;
        void_input_mouse_move(dx, dy);
        void_input_cursor(&px, &py);
        if (edges < 12 && ((int)px <= 0 || (int)py <= 0 || (int)px >= w - 1 || (int)py >= h - 1) && ++edges)
            void_log("[padmenu] pointer at an edge: %u,%u of %dx%d, the game has it at %d,%d", px, py, w, h, ui_x, ui_y);
    }
}

#ifndef UT3_PS5
/* Host test without a pad: UT3_TEST_PAD="x,y x,y ..." presses Cross every second while a video plays, then in the menu
 * drives the stick to each point (1280x720), clicks there, and waits. */
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
static void *test_thread(void *arg)
{
    const char *p = (const char *)arg;
    int tx, ty, n, quiet = 0, on = 0, play = 0;
    while (quiet < 1000) {                     /* 5 s of menu without a video */
        usleep(5000);
        int movie = void_loading_movie_playing();
        quiet = !movie && __atomic_load_n(&in_menu, __ATOMIC_ACQUIRE) ? quiet + 1 : 0;
        play = !movie && !__atomic_load_n(&in_menu, __ATOMIC_ACQUIRE) ? play + 1 : 0;       /* 30 s of play: open its menu */
        ut3_pad_frame(1, movie && (++on % 200) < 20 ? P_A : play % 6000 > 5900 ? P_START : 0, 0, 0, 0, 0, 0, 0);
    }
    while (sscanf(p, "%d,%d%n", &tx, &ty, &n) == 2) {
        p += n;
        for (int i = 0; i < 1600; ++i) {
            int x = tx - __atomic_load_n(&ui_x, __ATOMIC_RELAXED), y = ty - __atomic_load_n(&ui_y, __ATOMIC_RELAXED);
            if (abs(x) < 6 && abs(y) < 6) break;
            float l = hypotf((float)x, (float)y), tilt = (l > 100 ? 1.0f : 0.45f) * 32767.0f;
            ut3_pad_frame(1, 0, 0, 0, (int)((float)x / l * tilt), (int)(-(float)y / l * tilt), 0, 0);
            usleep(5000);
        }
        void_log("[test] want %d,%d: the game's pointer is at %d,%d", tx, ty, ui_x, ui_y);
        for (int i = 0; i < 2000; ++i) { ut3_pad_frame(1, i > 200 && i < 260 ? P_A : 0, 0, 0, 0, 0, 0, 0); usleep(5000); }
    }
    return NULL;
}
__attribute__((constructor)) static void test_start(void)
{
    const char *script = getenv("UT3_TEST_PAD");
    pthread_t t;
    if (script && *script && !pthread_create(&t, NULL, test_thread, (void *)script)) pthread_detach(t);
}
#endif
