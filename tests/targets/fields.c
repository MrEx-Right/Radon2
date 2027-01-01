/* Two checks between fields of the input itself: a 4-byte integer pair, then
 * an 8-byte tag pair. No constant gives the answer away. Runs of one byte are
 * refused, or filling a field with zeros would pass. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(void) {
    uint8_t b[64] = {0};
    if (read(0, b, sizeof(b)) < 28)
        return 0;
    for (int i = 1; i < 24; i++)
        if (b[i] == b[i - 1])
            return 0;
    uint32_t x, y;
    memcpy(&x, b, 4);
    memcpy(&y, b + 12, 4);
    if (x != y)
        return 1;
    if (memcmp(b + 4, b + 16, 8))
        return 2;
    abort();
}
