/* 'EV' crashes; links libctor_env.so (see ctor_env.c). */
#include <unistd.h>

int ctor_env_check(const char *b, long n);

int main(void) {
    char b[8];
    long n = read(0, b, sizeof(b));
    if (ctor_env_check(b, n))
        *(volatile int *)0 = 1;
    return 0;
}
