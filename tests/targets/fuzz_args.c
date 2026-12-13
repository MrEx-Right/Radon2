/* <rn2.h> in any evaluation order: BUF before LEN, LEN twice. */
#include <stdio.h>
#include <string.h>

#include <rn2.h>

static unsigned check(const unsigned char *buf, unsigned len) {
    return buf && len == 5 && !memcmp(buf, "hello", 5);
}

int main(void) {
    unsigned ok = check(RN2_FUZZ_BUF, RN2_FUZZ_LEN);
    printf("%u %u %u\n", ok, RN2_FUZZ_LEN, RN2_FUZZ_LEN);
    return 0;
}
