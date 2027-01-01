/* Crashes unless core dumps are off for good: a limit of 0 is ignored when
 * core_pattern pipes them to a program, 1 is not. */
#include <stdlib.h>
#include <sys/resource.h>
#include <unistd.h>

int main(void) {
    char b[8];
    struct rlimit rl;
    if (read(0, b, sizeof(b)) < 0 || getrlimit(RLIMIT_CORE, &rl))
        return 0;
    if (rl.rlim_cur != 1)
        abort();
    return 0;
}
