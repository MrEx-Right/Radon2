/* 'T': a basic block that starts with the target's own int3 must still
 * kill the target with SIGTRAP under rn2 -B (not loop on the trap). */
#include <unistd.h>

int main(void) {
    char c = 0;
    if (read(0, &c, 1) != 1)
        return 0;
    if (c == 'T')
        __asm__ volatile("int3");
    return 0;
}
