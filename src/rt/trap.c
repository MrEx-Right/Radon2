/*
 * Radon 2 runtime — binary mode one-shot breakpoint coverage.
 *
 * rn2 analyses the uninstrumented ELF, finds basic block starts and hands
 * the table over in shared memory. The fork server process plants an int3
 * (0xCC) on every block not yet seen. When a child hits one:
 *   - the SIGTRAP handler marks the block in the coverage map,
 *   - restores the original byte in the child and rewinds rip,
 *   - appends the block id to the shared "found" list.
 * Before the next fork the server restores those bytes in its own image,
 * so every block traps at most once over the whole campaign and the
 * steady-state overhead approaches zero.
 *
 * Must stay position independent (also linked into rn2-inject.bin): no
 * pointer-valued initialisers, no TLS.
 */
#include "rn2/config.h"
#include "rn2/protocol.h"
#include "sys.h"

static struct rn2_trap_hdr *hdr;
static uint64_t *addrs;
static uint8_t *orig, *done;
static uint32_t *found;
static uint8_t *cov;
static uint64_t bias;
static uint32_t nblocks;

#define UC_RIP_OFF (40 + 16 * 8) /* ucontext.uc_mcontext.gregs[REG_RIP] */
#define UC_RSP_OFF (40 + 15 * 8)

static long find_block(uint64_t link_addr) {
    long lo = 0, hi = (long)nblocks - 1;
    while (lo <= hi) {
        long mid = (lo + hi) >> 1;
        uint64_t a = addrs[mid];
        if (a == link_addr)
            return mid;
        if (a < link_addr)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

static void set_default(int sig) {
    struct rt_sigaction sa = {0};
    rt_sigaction(sig, &sa, 0);
}

/* siginfo_t.si_code: > 0 for faults the kernel raised itself (int3 gives
 * SI_KERNEL), <= 0 for signals sent with kill / tgkill / sigqueue. */
static int si_code(const void *info) { return ((const int *)info)[2]; }

#define SI_KERNEL 0x80

static void on_trap(int sig, void *info, void *ucv) {
    uint64_t *rip = (uint64_t *)((char *)ucv + UC_RIP_OFF);
    uint64_t at = *rip - 1;
    long id = find_block(at - bias);
    if (id < 0) {
        /* Not one of ours (single step, kill, the target's own int3): let
         * the target die of it. Do not look at rip - 1 first: it may be on
         * an unmapped page, and faulting here would report a SIGSEGV. */
        set_default(sig);
        rt_kill(rt_getpid(), sig);
        return;
    }
    /* A block address: inside a text segment made RWX at setup. */
    uint8_t now = *(volatile uint8_t *)at;
    if (now != 0xCC && now == orig[id] && orig[id] != 0xCC && si_code(info) == SI_KERNEL) {
        /* Two threads hit the same fresh trap; the other one already put the
         * original byte back. Just run the real instruction. */
        *rip = at;
        return;
    }
    if (now != 0xCC || orig[id] == 0xCC) {
        set_default(sig);
        rt_kill(rt_getpid(), sig);
        return;
    }
    *(volatile uint8_t *)at = orig[id];
    *rip = at;
    cov[id] = 1;
    uint32_t slot = __atomic_fetch_add(&hdr->found_count, 1, __ATOMIC_RELAXED);
    if (slot < nblocks)
        found[slot] = (uint32_t)id;
}

/* Hash every word in the 8 KB above sp that points into the program's text:
 * the return addresses, and now and then a stale one. Read through the
 * kernel, so a wild sp or the end of the stack cannot fault in here. */
static uint64_t stack_hash(uint64_t sp) {
    uint64_t h = 0, buf[128];
    uint32_t ntext = hdr->ntext;
    if (ntext > RN2_TRAP_MAX_TEXT)
        ntext = RN2_TRAP_MAX_TEXT;
    for (int k = 0; k < 8; k++, sp += sizeof(buf)) {
        struct {
            void *base;
            size_t len;
        } to = {buf, sizeof(buf)}, from = {(void *)sp, sizeof(buf)};
        long r = RN2_SYS(NR_process_vm_readv, rt_getpid(), &to, 1, &from, 1, 0);
        for (long i = 0; i < r / 8; i++) {
            uint64_t a = buf[i] - bias;
            for (uint32_t s = 0; s < ntext; s++)
                if (a >= hdr->text[s].lo && a < hdr->text[s].hi)
                    h = (h ^ a) * 0x9e3779b97f4a7c15ull;
        }
        if (r != (long)sizeof(buf))
            break;
    }
    return h;
}

/* Also runs on a hang: rn2 sends SIGABRT when the time is up. */
static void on_crash(int sig, void *info, void *ucv) {
    /* Link-time address: the load bias changes when the server restarts. */
    hdr->crash_addr = *(uint64_t *)((char *)ucv + UC_RIP_OFF) - bias;
    hdr->crash_stack = stack_hash(*(uint64_t *)((char *)ucv + UC_RSP_OFF));
    hdr->crash_sig = (uint32_t)sig;
    set_default(sig);
    /* A hardware fault re-executes on return and now kills with the default
     * action. A signal that was sent (raise, kill, abort) does not come
     * back by itself: send it again. */
    if (sig == 6 || si_code(info) <= 0)
        rt_kill(rt_getpid(), sig);
}

static void install(int sig, void (*fn)(int, void *, void *), int only_if_default) {
    struct rt_sigaction sa = {0}, old = {0};
    if (only_if_default) {
        rt_sigaction(sig, 0, &old);
        if (old.handler)
            return; /* the target (or a sanitizer) owns this signal */
    }
    sa.handler = (void *)fn;
    sa.flags = RT_SA_SIGINFO | RT_SA_RESTORER | RT_SA_NODEFER | RT_SA_ONSTACK;
    sa.restorer = __rn2_sigreturn;
    rt_sigaction(sig, &sa, 0);
}

HIDDEN void __rn2_trap_before_fork(void) {
    if (hdr->flags & RN2_TRAP_KEEP) {
        hdr->found_count = 0;
        return;
    }
    uint32_t n = hdr->found_count;
    if (n > nblocks)
        n = nblocks;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t id = found[i]; /* shared memory: the child may have scribbled on it */
        if (id < nblocks && !done[id]) {
            *(volatile uint8_t *)(addrs[id] + bias) = orig[id];
            done[id] = 1;
        }
    }
    hdr->found_count = 0;
}

HIDDEN int __rn2_trap_setup(char **envp, uint64_t at_entry, uint8_t *map) {
    int shm = rt_shm_id(rt_getenv(envp, RN2_ENV_TRAP_SHM));
    if (shm < 0 || !map)
        return -1;
    hdr = rt_shmat(shm);
    if (!hdr || hdr->magic != RN2_TRAP_MAGIC)
        return -1;

    /* Every forked child keeps the shared table writable, and a target with
     * a wild write can scribble on it. The fork server writes to the
     * addresses it holds, so it takes a private, read-only copy of
     * everything it trusts: a corrupted table can no longer make it write
     * anywhere else. done/found/flags stay shared; found ids are range
     * checked, and a corrupted done entry only re-arms a valid block. */
    nblocks = hdr->nblocks;
    size_t priv = ((size_t)nblocks * 9 + 4095) & ~(size_t)4095;
    uint8_t *copy = rt_mmap_anon(priv ? priv : 4096);
    if (!copy)
        return -1;
    const uint64_t *sh_addrs = rn2_trap_addrs(hdr);
    const uint8_t *sh_orig = rn2_trap_orig(hdr);
    addrs = (uint64_t *)copy;
    orig = copy + (size_t)nblocks * 8;
    for (uint32_t i = 0; i < nblocks; i++) {
        addrs[i] = sh_addrs[i];
        orig[i] = sh_orig[i];
    }
    if (priv)
        rt_mprotect((uintptr_t)copy, priv, 1 /* PROT_READ */);
    done = rn2_trap_done(hdr);
    found = rn2_trap_found(hdr);
    cov = map;
    bias = at_entry - hdr->entry_vaddr;

    /* One call per executable segment: a single call over their hull
     * fails with ENOMEM when unmapped space lies between them. */
    uint32_t ntext = hdr->ntext;
    if (!ntext || ntext > RN2_TRAP_MAX_TEXT)
        return -1;
    for (uint32_t s = 0; s < ntext; s++) {
        uintptr_t lo = (uintptr_t)(hdr->text[s].lo + bias) & ~(uintptr_t)4095;
        uintptr_t hi = ((uintptr_t)(hdr->text[s].hi + bias) + 4095) & ~(uintptr_t)4095;
        if (hi > lo && rt_mprotect(lo, hi - lo, 7 /* RWX */) < 0)
            return -1;
    }

    for (uint32_t i = 0; i < nblocks; i++)
        if (!done[i])
            *(volatile uint8_t *)(addrs[i] + bias) = 0xCC;

    /* Alternate stack so crash sites are recorded even on stack overflow. */
    void *alt = rt_mmap_anon(65536);
    if (alt) {
        struct {
            void *sp;
            int flags;
            size_t size;
        } ss = {alt, 0, 65536};
        RN2_SYS(NR_sigaltstack, &ss, 0, 0, 0, 0, 0);
    }

    install(RT_SIGTRAP, on_trap, 0);
    install(11, on_crash, 1); /* SIGSEGV */
    install(7, on_crash, 1);  /* SIGBUS */
    install(4, on_crash, 1);  /* SIGILL */
    install(8, on_crash, 1);  /* SIGFPE */
    install(6, on_crash, 1);  /* SIGABRT */
    return 0;
}
