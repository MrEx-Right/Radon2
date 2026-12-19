/* "GX" crashes inside the G block, "GK" goes through it and on. Binary
 * mode must still credit the G blocks to "GK" after "GX" reached them. */
#include <stdlib.h>
#include <unistd.h>

__attribute__((noinline)) static int gate(const char *b) {
    if (b[1] == 'X')
        abort();
    return b[1] == 'K' ? 2 : 1;
}

__attribute__((noinline)) static int after(int v) { return v * 3; }

int main(void) {
    char b[4] = {0};
    if (read(0, b, sizeof(b)) < 2)
        return 0;
    if (b[0] == 'G')
        return after(gate(b)) == 6 ? 0 : 1;
    return 0;
}
