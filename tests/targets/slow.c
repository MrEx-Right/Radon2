/* 'S' is slow (100 ms) but finite and reaches code no other input does.
 * With a short -t, binary mode must still queue it: its one-shot traps are
 * gone after the first run, so nothing else could ever report those blocks. */
#include <stdio.h>
#include <unistd.h>

__attribute__((noinline)) static int slow_path(int c) {
    usleep(100000);
    return c == 'S' ? 3 : 4;
}

int main(void) {
    char c = 0;
    if (read(0, &c, 1) != 1)
        return 0;
    if (c == 'S')
        printf("%d\n", slow_path(c));
    return 0;
}
