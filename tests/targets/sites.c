/* Different bugs that look alike from outside: the first byte picks one, a
 * second byte >= 0x80 sets it off. 1-3 abort(), 4-5 exit code 77, 6-7 call
 * NULL, a-d loop forever in code that normal inputs run too, s faults, k
 * kills the whole process group (and the fork server with it). e-h loop
 * forever as well, but any other second byte than A takes 100 ms there. */
#include <signal.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static volatile unsigned sink;
static void (*volatile null_fn)(void);

#define ABORT(n) __attribute__((noinline)) static void abort_##n(int bad) { if (bad) abort(); sink += n; }
#define EXIT(n) __attribute__((noinline)) static void exit_##n(int bad) { if (bad) _exit(77); sink += n; }
#define NULLCALL(n) __attribute__((noinline)) static void null_##n(int bad) { if (bad) { null_fn(); sink = n; } sink += n; }
#define LOOP(n) __attribute__((noinline)) static void loop_##n(int bad) { for (unsigned i = 0; i < 9; i += !bad) sink += n; }
#define SLOW(n) __attribute__((noinline)) static void slow_##n(int bad, int ms) { \
    for (long end = now_ms() + ms; bad || now_ms() < end;) sink += n; }
static long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
ABORT(1) ABORT(2) ABORT(3) EXIT(4) EXIT(5) NULLCALL(6) NULLCALL(7)
LOOP(11) LOOP(12) LOOP(13) LOOP(14)
SLOW(21) SLOW(22) SLOW(23) SLOW(24)

int main(void) {
    unsigned char b[16] = {0};
    if (read(0, b, sizeof(b)) < 2)
        return 0;
    int bad = b[1] >= 0x80, ms = b[1] == 'A' ? 1 : 100;
    switch (b[0]) {
    case '1': abort_1(bad); break;
    case '2': abort_2(bad); break;
    case '3': abort_3(bad); break;
    case '4': exit_4(bad); break;
    case '5': exit_5(bad); break;
    case '6': null_6(bad); break;
    case '7': null_7(bad); break;
    case 'a': loop_11(bad); break;
    case 'b': loop_12(bad); break;
    case 'c': loop_13(bad); break;
    case 'd': loop_14(bad); break;
    case 'e': slow_21(bad, ms); break;
    case 'f': slow_22(bad, ms); break;
    case 'g': slow_23(bad, ms); break;
    case 'h': slow_24(bad, ms); break;
    case 's': if (bad) *(volatile int *)8 = 1; break;
    case 'k': if (bad) kill(0, SIGKILL); break;
    }
    return 0;
}
