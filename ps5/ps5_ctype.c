/* The console's libc does not export the helpers its own ctype.h inlines call (__getCurrentRuneLocale, ___runetype,
 * ___tolower, ___toupper). The lifted host code uses isalpha() and friends, so the title provides them: C locale, ASCII. */
#define __RUNETYPE_INTERNAL
#include <ctype.h>
#include <runetype.h>
#include <string.h>

static _RuneLocale g_loc;
static int g_ready;

static void ctype_fill(void) {
    memset(&g_loc, 0, sizeof g_loc);
    memcpy(g_loc.__magic, _RUNE_MAGIC_1, 8);
    memcpy(g_loc.__encoding, "NONE", 5);
    g_loc.__invalid_rune = 0xFFFD;
    for (int c = 0; c < _CACHED_RUNES; c++) {
        unsigned long t = 0;
        if (c < 128) {
            const int up = c >= 'A' && c <= 'Z', lo = c >= 'a' && c <= 'z', dg = c >= '0' && c <= '9';
            if (c < 32 || c == 127) t |= _CTYPE_C;
            if (up) t |= _CTYPE_A | _CTYPE_U | _CTYPE_G | _CTYPE_R | (unsigned long)(c - 'A' + 10) * (c <= 'F');
            if (lo) t |= _CTYPE_A | _CTYPE_L | _CTYPE_G | _CTYPE_R | (unsigned long)(c - 'a' + 10) * (c <= 'f');
            if (dg) t |= _CTYPE_D | _CTYPE_G | _CTYPE_R | _CTYPE_N | (unsigned long)(c - '0');
            if ((up && c <= 'F') || (lo && c <= 'f') || dg) t |= _CTYPE_X;
            if (c == ' ') t |= _CTYPE_S | _CTYPE_B | _CTYPE_R;
            if (c >= 9 && c <= 13) t |= _CTYPE_S;
            if (c == 9) t |= _CTYPE_B;
            if (c > 32 && c < 127 && !up && !lo && !dg) t |= _CTYPE_P | _CTYPE_G | _CTYPE_R;
        }
        g_loc.__runetype[c] = t;
        g_loc.__maplower[c] = (c >= 'A' && c <= 'Z') ? c + 32 : c;
        g_loc.__mapupper[c] = (c >= 'a' && c <= 'z') ? c - 32 : c;
    }
    g_ready = 1;
}

const _RuneLocale *__getCurrentRuneLocale(void) {
    if (!g_ready) ctype_fill();
    return &g_loc;
}
unsigned long ___runetype(__ct_rune_t c) {
    if (!g_ready) ctype_fill();
    return (c >= 0 && c < _CACHED_RUNES) ? g_loc.__runetype[c] : 0;
}
__ct_rune_t ___tolower(__ct_rune_t c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
__ct_rune_t ___toupper(__ct_rune_t c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }
