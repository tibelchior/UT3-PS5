#ifdef UT3_PS5
/* The guest window on the console. An installed title's anonymous mappings are charged to a small flexible budget, so
 * (as in the I76/GNM runtimes) the 4 GiB window is a reserved virtual range at the fixed base the lifted code was
 * compiled against, and committed parts are backed by direct memory in 64 KiB units mapped over it. Backing stays
 * mapped for the life of the process; decommit zeroes. Guest page protections are not enforced by the hardware here:
 * the host checks guest accesses against its own page map (range_access), and a guest fault is fatal either way. */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <ps5platform/shm.h>

#define WIN_CHUNK 0x10000u
#define WIN_SPAN 0x100000000ull
#define WIN_MAX_RUN (64u * 1024 * 1024)

static uint8_t *win_base;
static uint8_t win_mapped[WIN_SPAN / WIN_CHUNK];
static uint64_t win_bytes;
static pthread_mutex_t win_lock = PTHREAD_MUTEX_INITIALIZER;
extern void void_log(const char *fmt, ...);

extern int sceKernelReserveVirtualRange(void **addr, size_t len, int flags, size_t alignment);
extern int sceKernelMunmap(void *addr, size_t len);

/* What the kernel grants around the window's fixed address: logged once, each probe released at once. */
static void probe_va(void)
{
    static const unsigned long long hints[] = {0x2000000000ull, 0x1000000000ull, 0x1800000000ull, 0x2400000000ull, 0x3000000000ull, 0x4000000000ull};
    static const unsigned long long sizes[] = {0x100000000ull, 0x80000000ull, 0x40000000ull, 0x10000000ull};
    for (unsigned h = 0; h < sizeof hints / sizeof *hints; ++h)
        for (unsigned z = 0; z < sizeof sizes / sizeof *sizes; ++z) {
            void *at = (void *)(uintptr_t)hints[h];
            int rc = sceKernelReserveVirtualRange(&at, (size_t)sizes[z], 0, 0x10000);
            void_log("[ps5-win] probe hint %llx size %llx -> rc 0x%X at %p", hints[h], sizes[z], (unsigned)rc, rc == 0 ? at : NULL);
            if (rc == 0) sceKernelMunmap(at, (size_t)sizes[z]);
            if (rc == 0 && at == (void *)(uintptr_t)hints[h]) break;
        }
}

void *ps5_win_reserve(void *want, size_t bytes)
{
    probe_va();
    void *at = want;
    int rc = sceKernelReserveVirtualRange(&at, bytes, 0, 0x10000);
    if (rc == 0 && at == want) {
        win_base = at;
        void_log("[ps5-win] guest window reserved at %p (%zu MiB)", at, bytes >> 20);
        return at;
    }
    void_log("[ps5-win] direct reserve at %p: rc 0x%X, placed %p", want, (unsigned)rc, rc == 0 ? at : NULL);
    if (rc == 0) sceKernelMunmap(at, bytes);
    return MAP_FAILED;
}

/* Backs every unbacked chunk of [addr, addr+len). Returns 0, or -1 with errno set. */
static int win_commit(uint8_t *addr, size_t len)
{
    uint64_t first = (uint64_t)(addr - win_base) / WIN_CHUNK, last = ((uint64_t)(addr - win_base) + len + WIN_CHUNK - 1) / WIN_CHUNK;
    if (last > WIN_SPAN / WIN_CHUNK) { errno = EINVAL; return -1; }
    pthread_mutex_lock(&win_lock);
    for (uint64_t c = first; c < last;) {
        if (win_mapped[c]) { ++c; continue; }
        uint64_t e = c;
        while (e < last && !win_mapped[e] && (e - c) * WIN_CHUNK < WIN_MAX_RUN) ++e;
        uint8_t *at = win_base + c * WIN_CHUNK;
        size_t n = (size_t)(e - c) * WIN_CHUNK;
        struct ps5_shm shm;
        void *view = NULL;
        int rc = ps5_shm_create(n, &shm);
        const char *stage = "create";
        if (!rc) {
            stage = "map";
            rc = ps5_shm_map(&shm, 0, n, at, PS5_SHM_READ | PS5_SHM_WRITE, PS5_SHM_FIXED, &view);
            if (!rc && view != (void *)at) rc = PS5_SHM_NO_PLACE;
        }
        if (rc) {
            void_log("[ps5-win] commit %08llX+%zX failed in %s: 0x%X (%llu MiB backed)", (unsigned long long)(c * WIN_CHUNK), n, stage,
                     (unsigned)rc, (unsigned long long)(win_bytes >> 20));
            pthread_mutex_unlock(&win_lock);
            errno = ENOMEM;
            return -1;
        }
        memset(at, 0, n);   /* direct memory is handed out as it was released */
        for (uint64_t k = c; k < e; ++k) win_mapped[k] = 1;
        win_bytes += n;
        c = e;
    }
    pthread_mutex_unlock(&win_lock);
    return 0;
}

int ps5_win_protect(void *addr, size_t len, int prot)
{
    if (prot == PROT_NONE) return 0;      /* contents stay, access is checked by the host's page map */
    return win_commit(addr, len);
}

/* Zeroes the backed parts of [addr, addr+len); unbacked chunks are already as good as zero when backed later. */
int ps5_win_decommit(void *addr, size_t len)
{
    uint8_t *p = addr, *end = p + len;
    while (p < end) {
        uint64_t c = (uint64_t)(p - win_base) / WIN_CHUNK;
        uint8_t *next = win_base + (c + 1) * WIN_CHUNK;
        if (next > end) next = end;
        if (win_mapped[c]) memset(p, 0, (size_t)(next - p));
        p = next;
    }
    return 0;
}

/* MapViewOfFile: the console maps no files into this range, so the view is a copy (writes do not reach the file). */
void *ps5_win_map_file(void *addr, size_t len, int prot, int fd, off_t offset)
{
    (void)prot;
    if (win_commit(addr, len)) return MAP_FAILED;
    uint8_t *p = addr;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, p + done, len - done, offset + (off_t)done);
        if (n <= 0) break;
        done += (size_t)n;
    }
    return addr;
}
#endif
