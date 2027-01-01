/*
 * Radon 2 runtime — freestanding helpers shared by every runtime flavour
 * (rn2-rt.o, rn2-preload.so, rn2-inject.bin). No libc, no TLS, no
 * absolute relocations in initialised data (the injection blob must stay
 * position independent).
 */
#ifndef RN2_RT_SYS_H
#define RN2_RT_SYS_H

#include <stddef.h>
#include <stdint.h>

#define HIDDEN __attribute__((visibility("hidden")))
#define EXPORT __attribute__((visibility("default")))

HIDDEN long __rn2_sys6(long nr, long a1, long a2, long a3, long a4, long a5,
                       long a6);
HIDDEN void __rn2_sigreturn(void);

#define RN2_SYS(nr, a, b, c, d, e, f)                                         \
    __rn2_sys6((nr), (long)(a), (long)(b), (long)(c), (long)(d), (long)(e),  \
               (long)(f))

enum {
    NR_read = 0,
    NR_write = 1,
    NR_open = 2,
    NR_close = 3,
    NR_mmap = 9,
    NR_mprotect = 10,
    NR_rt_sigaction = 13,
    NR_sigaltstack = 131,
    NR_shmat = 30,
    NR_getpid = 39,
    NR_fork = 57,
    NR_wait4 = 61,
    NR_kill = 62,
    NR_exit_group = 231,
    NR_process_vm_readv = 310,
};

#define RT_SIGTRAP 5
#define RT_SIGSTOP 19
#define RT_SIGCONT 18
#define RT_SA_SIGINFO 0x4u
#define RT_SA_ONSTACK 0x08000000u
#define RT_SA_RESTORER 0x04000000u
#define RT_SA_NODEFER 0x40000000u
#define RT_WUNTRACED 2

struct rt_sigaction {
    void *handler;
    unsigned long flags;
    void (*restorer)(void);
    uint64_t mask;
};

static inline long rt_read(int fd, void *buf, size_t n) {
    return RN2_SYS(NR_read, fd, buf, n, 0, 0, 0);
}
static inline long rt_write(int fd, const void *buf, size_t n) {
    return RN2_SYS(NR_write, fd, buf, n, 0, 0, 0);
}
static inline long rt_close(int fd) { return RN2_SYS(NR_close, fd, 0, 0, 0, 0, 0); }
static inline long rt_getpid(void) { return RN2_SYS(NR_getpid, 0, 0, 0, 0, 0, 0); }
static inline long rt_kill(long pid, int sig) {
    return RN2_SYS(NR_kill, pid, sig, 0, 0, 0, 0);
}
static inline long rt_wait4(long pid, int *status, int options) {
    return RN2_SYS(NR_wait4, pid, status, options, 0, 0, 0);
}
static inline __attribute__((noreturn)) void rt_exit(int code) {
    for (;;)
        RN2_SYS(NR_exit_group, code, 0, 0, 0, 0, 0);
}
static inline void *rt_shmat(int id) {
    long r = RN2_SYS(NR_shmat, id, 0, 0, 0, 0, 0);
    return (r < 0 && r > -4096) ? (void *)0 : (void *)r;
}
static inline long rt_mprotect(uintptr_t addr, size_t len, int prot) {
    return RN2_SYS(NR_mprotect, addr, len, prot, 0, 0, 0);
}
static inline void *rt_mmap_anon(size_t len) {
    long r = RN2_SYS(NR_mmap, 0, len, 3 /* RW */, 0x22 /* PRIVATE|ANON */, -1, 0);
    return (r < 0 && r > -4096) ? (void *)0 : (void *)r;
}
static inline long rt_sigaction(int sig, const struct rt_sigaction *act,
                                struct rt_sigaction *old) {
    return RN2_SYS(NR_rt_sigaction, sig, act, old, 8, 0, 0);
}

static inline const char *rt_getenv(char **envp, const char *name) {
    if (!envp)
        return 0;
    for (; *envp; envp++) {
        const char *e = *envp, *n = name;
        while (*n && *e == *n) {
            e++;
            n++;
        }
        if (!*n && *e == '=')
            return e + 1;
    }
    return 0;
}

static inline long rt_atol(const char *s) {
    long v = 0;
    int neg = 0;
    if (*s == '-') {
        neg = 1;
        s++;
    }
    while (*s >= '0' && *s <= '9')
        v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

/* Shared memory id from the environment: digits only. An empty or garbled
 * value must not turn into id 0, a valid segment of someone else. */
static inline int rt_shm_id(const char *s) {
    if (!s || *s < '0' || *s > '9')
        return -1;
    long v = rt_atol(s);
    return v > 0x7fffffffL ? -1 : (int)v;
}

/* Locate the auxiliary vector that follows envp on the initial stack.
 * Only valid while envp still is the kernel's array: setenv() / unsetenv()
 * in an earlier constructor moves or shortens libc's environ. */
static inline uint64_t rt_auxv_get(char **envp, uint64_t type) {
    if (!envp)
        return 0;
    while (*envp)
        envp++;
    uint64_t *av = (uint64_t *)(envp + 1);
    for (; av[0]; av += 2)
        if (av[0] == type)
            return av[1];
    return 0;
}

/* The kernel's own copy of the aux vector, whatever libc did to environ.
 * 0 if /proc is not mounted or the entry is missing. */
static inline uint64_t rt_auxv_proc(uint64_t type) {
    static const char path[] = "/proc/self/auxv";
    long fd = RN2_SYS(NR_open, path, 0 /* O_RDONLY */, 0, 0, 0, 0);
    if (fd < 0)
        return 0;
    uint64_t pair[2], val = 0;
    for (;;) {
        long got = 0;
        while (got < (long)sizeof(pair)) {
            long r = rt_read((int)fd, (char *)pair + got, sizeof(pair) - (size_t)got);
            if (r == -4 /* EINTR */)
                continue;
            if (r <= 0)
                break;
            got += r;
        }
        if (got != (long)sizeof(pair) || !pair[0])
            break;
        if (pair[0] == type) {
            val = pair[1];
            break;
        }
    }
    rt_close((int)fd);
    return val;
}

/* ---- fork server (forksrv.c) ---- */

/* Hooks the fork server calls; all optional. Assigned at run time only. */
struct rn2_fs_hooks {
    long (*fork_fn)(void);    /* libc fork() when available */
    void (*before_fork)(void); /* binary mode: drop found traps in parent */
    void (*in_child)(void);    /* reset per-execution state */
};

/* Runs the fork server. Returns 0 inside each forked child (continue the
 * target), -1 if no rn2 is listening (standalone run). Never returns in
 * the server process itself. */
HIDDEN int __rn2_forkserver(uint16_t flags, uint32_t map_size,
                            const struct rn2_fs_hooks *hooks);

/* ---- binary mode traps (trap.c) ---- */
HIDDEN int __rn2_trap_setup(char **envp, uint64_t at_entry, uint8_t *map);
HIDDEN void __rn2_trap_before_fork(void);

#endif
