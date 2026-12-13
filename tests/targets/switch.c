/* Regression: v1 radon-cc injected code into .rodata jump tables, turning
 * every dense switch() into a SIGSEGV. Must print 40 for input "3".
 *
 * Every case has its own side effect, so the switch stays a real jump table
 * with one block per case. With bare "return 10/20/30..." clang -O2 folds
 * the whole switch into arithmetic plus a cmov: the program then has a
 * single edge and the fuzzer has nothing to discover (empty-seed test). */
#include <stdio.h>

static volatile int trace;

static int pick(int x) {
    switch (x) {
    case 0: trace = 0x1d; return 10;
    case 1: trace++; return 20;
    case 2: trace ^= 0x55; return 30;
    case 3: trace -= 7; return 40;
    case 4: trace <<= 1; return 50;
    case 5: trace |= 0x100; return 60;
    case 6: trace &= 0xf0; return 70;
    default: return -1;
    }
}

int main(void) {
    int c = getchar();
    printf("%d\n", pick(c - '0'));
    return 0;
}
