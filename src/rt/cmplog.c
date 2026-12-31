/*
 * Radon 2 runtime — comparison log (targets built with RN2_CMPLOG=1).
 *
 * The compiler's -fsanitize-coverage=trace-cmp calls the hooks below before
 * every integer comparison and switch; rn2-cc also redirects memcmp() and
 * friends here with -Wl,--wrap. Operands that differ go to a shared log
 * (struct rn2_cmp_log) which rn2 -c reads to write the expected bytes into
 * the input. Without rn2 the log pointer stays NULL and nothing is recorded.
 *
 * Kept out of rn2-rt.o: this object is linked into executables and shared
 * libraries as is, so its hidden hooks must stay global.
 */
#include "rn2/config.h"
#include "rn2/protocol.h"
#include "sys.h"

EXPORT struct rn2_cmp_log *__rn2_cmp_ptr;

static volatile const char rn2_cmplog_mark[] __attribute__((used)) = RN2_MARK_CMPLOG;

/* Called by the runtime constructor (cov.c) before the fork server starts. */
HIDDEN void __rn2_cmp_init(struct rn2_cmp_log *log);
HIDDEN void __rn2_cmp_init(struct rn2_cmp_log *log) { __rn2_cmp_ptr = log; }

static inline uint32_t site_of(const void *pc) {
    uint64_t h = (uint64_t)pc * 0x9e3779b97f4a7c15ull;
    return (uint32_t)(h >> 32) & (RN2_CMP_SITES - 1);
}

/* Count this evaluation of the comparison; 1 if it should be logged. */
static inline int site_enter(struct rn2_cmp_log *l, uint32_t site, uint16_t *nth) {
    struct rn2_cmp_site *s = &l->site[site];
    uint16_t c = s->calls;
    if (c == 0xffff)
        return 0;
    s->calls = (uint16_t)(c + 1);
    *nth = c;
    return s->logged < RN2_CMP_PER_SITE;
}

static void log_ins(uint32_t site, uint64_t a, uint64_t b, unsigned size, unsigned flags) {
    struct rn2_cmp_log *l = __rn2_cmp_ptr;
    uint16_t nth;
    if (!l || !site_enter(l, site, &nth) || a == b)
        return;
    struct rn2_cmp_site *s = &l->site[site];
    if (s->logged && s->last < RN2_CMP_MAX_INS) { /* loops: skip exact repeats */
        const struct rn2_cmp_ins *p = &l->ins[s->last];
        if (p->a == a && p->b == b && p->site == site)
            return;
    }
    uint32_t i = l->n_ins;
    if (i >= RN2_CMP_MAX_INS)
        return;
    l->n_ins = i + 1;
    s->logged++;
    s->last = i;
    struct rn2_cmp_ins *e = &l->ins[i];
    e->site = site;
    e->nth = nth;
    e->size = (uint8_t)size;
    e->flags = (uint8_t)flags;
    e->a = a;
    e->b = b;
}

#define SITE() site_of(__builtin_return_address(0))

/* The compilers know these names as builtins with their own prototypes:
 * define ours under other C names. */
#define HOOK(cname, sym) HIDDEN void cname(uint64_t a, uint64_t b) __asm__(sym)
#define DEF(n, type, size)                                                             \
    HOOK(cov_cmp##n, "__sanitizer_cov_trace_cmp" #n);                                  \
    void cov_cmp##n(uint64_t a, uint64_t b) {                                          \
        log_ins(SITE(), (type)a, (type)b, size, 0);                                    \
    }                                                                                  \
    HOOK(cov_const_cmp##n, "__sanitizer_cov_trace_const_cmp" #n);                      \
    void cov_const_cmp##n(uint64_t a, uint64_t b) {                                    \
        log_ins(SITE(), (type)a, (type)b, size, RN2_CMP_CONST_A);                      \
    }
DEF(1, uint8_t, 1)
DEF(2, uint16_t, 2)
DEF(4, uint32_t, 4)
DEF(8, uint64_t, 8)

/* cases: [0] number of cases, [1] width of val in bits, [2..] the values */
HIDDEN void cov_switch(uint64_t val, const uint64_t *cases) __asm__("__sanitizer_cov_trace_switch");
void cov_switch(uint64_t val, const uint64_t *cases) {
    if (!__rn2_cmp_ptr)
        return;
    uint32_t site = SITE();
    uint64_t n = cases[0], bits = cases[1];
    if (n > RN2_CMP_MAX_CASES)
        n = RN2_CMP_MAX_CASES;
    unsigned size = bits > 32 ? 8 : bits > 16 ? 4 : bits > 8 ? 2 : 1;
    uint64_t mask = size == 8 ? ~0ull : (1ull << (size * 8)) - 1;
    for (uint64_t i = 0; i < n; i++)
        log_ins((site + (uint32_t)i) & (RN2_CMP_SITES - 1), cases[2 + i] & mask, val & mask, size,
                RN2_CMP_CONST_A);
}

/* Not used, but the compiler emits calls to them. */
HIDDEN void cov_float(void) __asm__("__sanitizer_cov_trace_cmpf");
void cov_float(void) {}
HIDDEN void cov_double(void) __asm__("__sanitizer_cov_trace_cmpd");
void cov_double(void) {}
HIDDEN void cov_guard(void) __asm__("__sanitizer_cov_trace_pc_guard");
void cov_guard(void) {}
HIDDEN void cov_guard_init(void) __asm__("__sanitizer_cov_trace_pc_guard_init");
void cov_guard_init(void) {}

/* ------------------------------------------------- memcmp and friends -- */

static void log_rtn(uint32_t site, const uint8_t *a, size_t la, const uint8_t *b, size_t lb,
                    unsigned flags) {
    struct rn2_cmp_log *l = __rn2_cmp_ptr;
    uint16_t nth;
    if (!l || !site_enter(l, site, &nth))
        return;
    if (la > RN2_CMP_RTN_LEN) {
        la = RN2_CMP_RTN_LEN;
        flags |= RN2_CMP_LONG_A;
    }
    if (lb > RN2_CMP_RTN_LEN) {
        lb = RN2_CMP_RTN_LEN;
        flags |= RN2_CMP_LONG_B;
    }
    if (la == lb) {
        size_t i = 0;
        while (i < la && a[i] == b[i])
            i++;
        if (i == la)
            return;
    }
    uint32_t i = l->n_rtn;
    if (i >= RN2_CMP_MAX_RTN)
        return;
    l->n_rtn = i + 1;
    l->site[site].logged++;
    struct rn2_cmp_rtn *e = &l->rtn[i];
    e->site = site;
    e->nth = nth;
    e->la = (uint8_t)la;
    e->lb = (uint8_t)lb;
    e->flags = (uint8_t)flags;
    for (size_t k = 0; k < la; k++)
        e->a[k] = a[k];
    for (size_t k = 0; k < lb; k++)
        e->b[k] = b[k];
}

/* Length up to the NUL, at most n; one more than the log holds is enough. */
static size_t slen(const char *s, size_t n) {
    size_t i = 0;
    if (n > RN2_CMP_RTN_LEN + 1)
        n = RN2_CMP_RTN_LEN + 1;
    while (i < n && s[i])
        i++;
    return i;
}

#define U8(p) ((const uint8_t *)(p))
#define ANY ((size_t)-1)

#define WRAP_MEM(fn)                                                                   \
    int __real_##fn(const void *a, const void *b, size_t n);                           \
    HIDDEN int __wrap_##fn(const void *a, const void *b, size_t n);                    \
    int __wrap_##fn(const void *a, const void *b, size_t n) {                          \
        if (__rn2_cmp_ptr && n)                                                        \
            log_rtn(SITE(), U8(a), n, U8(b), n, 0);                                    \
        return __real_##fn(a, b, n);                                                   \
    }
WRAP_MEM(memcmp)
WRAP_MEM(bcmp)

#define WRAP_STR(fn)                                                                   \
    int __real_##fn(const char *a, const char *b);                                     \
    HIDDEN int __wrap_##fn(const char *a, const char *b);                              \
    int __wrap_##fn(const char *a, const char *b) {                                    \
        if (__rn2_cmp_ptr)                                                             \
            log_rtn(SITE(), U8(a), slen(a, ANY), U8(b), slen(b, ANY), RN2_CMP_STR);    \
        return __real_##fn(a, b);                                                      \
    }
WRAP_STR(strcmp)
WRAP_STR(strcasecmp)

#define WRAP_STRN(fn)                                                                  \
    int __real_##fn(const char *a, const char *b, size_t n);                           \
    HIDDEN int __wrap_##fn(const char *a, const char *b, size_t n);                    \
    int __wrap_##fn(const char *a, const char *b, size_t n) {                          \
        if (__rn2_cmp_ptr && n)                                                        \
            log_rtn(SITE(), U8(a), slen(a, n), U8(b), slen(b, n), RN2_CMP_STR);        \
        return __real_##fn(a, b, n);                                                   \
    }
WRAP_STRN(strncmp)
WRAP_STRN(strncasecmp)

/* Searches: the needle is wanted at the start of the haystack. */
char *__real_strstr(const char *h, const char *n);
HIDDEN char *__wrap_strstr(const char *h, const char *n);
char *__wrap_strstr(const char *h, const char *n) {
    char *r = __real_strstr(h, n);
    if (__rn2_cmp_ptr && !r)
        log_rtn(SITE(), U8(h), slen(h, ANY), U8(n), slen(n, ANY), RN2_CMP_SEARCH);
    return r;
}
void *__real_memmem(const void *h, size_t hl, const void *n, size_t nl);
HIDDEN void *__wrap_memmem(const void *h, size_t hl, const void *n, size_t nl);
void *__wrap_memmem(const void *h, size_t hl, const void *n, size_t nl) {
    void *r = __real_memmem(h, hl, n, nl);
    if (__rn2_cmp_ptr && !r)
        log_rtn(SITE(), U8(h), hl, U8(n), nl, RN2_CMP_SEARCH);
    return r;
}
