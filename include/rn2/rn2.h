/*
 * Radon 2 — public harness header.
 *
 *   #include <rn2.h>          (rn2-cc adds the include path automatically)
 *
 *   RN2_FUZZ_INIT();                    // file scope: shared-memory test cases
 *   int main(void) {
 *       RN2_INIT();                     // optional: defer the fork server here
 *       while (RN2_LOOP(10000)) {       // persistent mode
 *           unsigned len = RN2_FUZZ_LEN;
 *           unsigned char *buf = RN2_FUZZ_BUF;
 *           target_function(buf, len);
 *       }
 *   }
 *
 * RN2_FUZZ_LEN and RN2_FUZZ_BUF may be used in any order and as often as
 * needed within one iteration (target_function(RN2_FUZZ_BUF, RN2_FUZZ_LEN)
 * is fine): the test case is fetched once per iteration.
 *
 * Built without rn2-cc the macros degrade gracefully: the loop runs once and
 * the test case is read from stdin, so the same harness works for triage.
 */
#ifndef RN2_PUBLIC_H
#define RN2_PUBLIC_H

#ifdef __RN2_COMPILER

#ifdef __cplusplus
extern "C" {
#endif
int __rn2_persistent_loop(unsigned int max_iterations);
void __rn2_manual_init(void);
unsigned int __rn2_fuzz_len_get(void);
extern unsigned char *__rn2_fuzz_ptr;
#ifdef __cplusplus
}
#endif

#define RN2_LOOP(n)                                                          \
    __extension__({                                                          \
        static volatile const char *__rn2_mark_p __attribute__((used)) =     \
            "##RN2_PERSISTENT##";                                            \
        __rn2_persistent_loop(n);                                            \
    })

#define RN2_INIT()                                                           \
    do {                                                                     \
        static volatile const char *__rn2_mark_d __attribute__((used)) =     \
            "##RN2_DEFER##";                                                 \
        __rn2_manual_init();                                                 \
    } while (0)

#define RN2_FUZZ_INIT()                                                      \
    static volatile const char *__rn2_mark_tc __attribute__((used)) =        \
        "##RN2_SHM_TC##"

#define RN2_FUZZ_LEN (__rn2_fuzz_len_get())
#define RN2_FUZZ_BUF (__rn2_fuzz_ptr)

#else /* plain compiler: single run, test case from stdin */

#include <unistd.h>

static inline int __rn2_once(void) {
    static int done;
    return done++ == 0;
}
static unsigned char __rn2_fallback_buf[1u << 20];
static inline unsigned int __rn2_fallback_len(void) {
    static int have;
    static unsigned int len; /* stdin is consumed: later calls reuse it */
    if (have)
        return len;
    unsigned int n = 0;
    while (n < sizeof(__rn2_fallback_buf)) { /* bound visible to _FORTIFY_SOURCE */
        ssize_t r = read(0, __rn2_fallback_buf + n, sizeof(__rn2_fallback_buf) - n);
        if (r <= 0)
            break;
        n += (unsigned int)r;
    }
    have = 1;
    len = n;
    return n;
}

#define RN2_LOOP(n) __rn2_once()
#define RN2_INIT() do { } while (0)
#define RN2_FUZZ_INIT() struct __rn2_unused_fuzz_init
#define RN2_FUZZ_LEN (__rn2_fallback_len())
#define RN2_FUZZ_BUF (__rn2_fallback_buf)

#endif
#endif
