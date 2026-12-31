/* A chain of multi-byte checks, each hopeless to guess blindly: a big-endian
 * word, an 8-byte memcmp, a 16-bit field, a string and a decimal number.
 * abort() behind all of them. With -DLIB / -DMAIN the checks live in a
 * shared library. Built with RN2_CMPLOG=1 it is the companion for rn2 -c. */
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int check(const uint8_t *b, long n);

#ifndef MAIN
int check(const uint8_t *b, long n) {
    if (n < 22)
        return 0;
    uint32_t w = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
    if (w != 0x52414E32)
        return 1;
    if (memcmp(b + 4, "\xde\xad\xbe\xef\x13\x37\xca\xfe", 8))
        return 2;
    uint16_t h;
    memcpy(&h, b + 12, 2);
    if (h != 0xBEEF)
        return 3;
    if (strncmp((const char *)b + 14, "secret:", 7))
        return 4;
    if (atoi((const char *)b + 21) != 1234567)
        return 5;
    return 6;
}
#endif

#ifndef LIB
int main(int argc, char **argv) {
    uint8_t b[128] = {0};
    int fd = argc > 1 ? open(argv[1], O_RDONLY) : 0;
    long n = read(fd, b, sizeof(b) - 1);
    if (check(b, n) == 6)
        abort();
    return 0;
}
#endif
