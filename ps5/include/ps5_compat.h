/* Force-included when compiling the upstream (Android/Linux) host layer for Prospero (FreeBSD-based libc). */
#ifndef UT3_PS5_COMPAT_H
#define UT3_PS5_COMPAT_H
#include <sys/types.h>
#include <sys/mman.h>
#include <poll.h>
#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0
#endif
#ifndef POLLRDHUP
#define POLLRDHUP 0
#endif
/* No Android thread-affinity / ADPF on the console: CPU sets exist only so the code compiles, pinning fails and is skipped. */
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <string.h>
#ifndef CPU_SETSIZE
#define CPU_SETSIZE 64
typedef struct { uint64_t bits; } cpu_set_t;
#define CPU_ZERO(s) ((s)->bits = 0)
#define CPU_SET(i, s) ((s)->bits |= 1ull << (i))
#define CPU_ISSET(i, s) (((s)->bits >> (i)) & 1ull)
#define CPU_COUNT(s) __builtin_popcountll((s)->bits)
static inline int sched_getaffinity(int pid, size_t n, cpu_set_t *s) { (void)pid; (void)n; (void)s; return -1; }
static inline int sched_setaffinity(int pid, size_t n, const cpu_set_t *s) { (void)pid; (void)n; (void)s; return -1; }
static inline int pthread_setaffinity_np(pthread_t t, size_t n, const cpu_set_t *s) { (void)t; (void)n; (void)s; return -1; }
#endif
static inline int pthread_setname_np(pthread_t t, const char *n) { (void)t; (void)n; return 0; }
static inline int ut3_gettid(void) { return (int)(((uintptr_t)pthread_self() & 0x3fffffff) | 1); }
#endif
