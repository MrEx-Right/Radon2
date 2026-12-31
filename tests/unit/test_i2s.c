#include <stdio.h>
#include <string.h>

#include "core/engine/i2s.h"
#include "t.h"

static void find_needs_both_versions(void) {
    /* "AB" sits at 0 and 4 in the original; colorizing turned it into "xy"
     * at 0 only, so only offset 0 follows the comparison. */
    const uint8_t org[] = "AB..AB..", col[] = "xy..zz..";
    uint32_t pos[4];
    CHECK(rn2_i2s_find(col, org, 8, (const uint8_t *)"xy", (const uint8_t *)"AB", 2, pos, 4) == 1);
    CHECK(pos[0] == 0);
    CHECK(rn2_i2s_find(org, org, 8, (const uint8_t *)"AB", (const uint8_t *)"AB", 2, pos, 4) == 2);
    CHECK(pos[0] == 0 && pos[1] == 4);
    /* more matches than max: reported as max + 1 */
    CHECK(rn2_i2s_find(org, org, 8, (const uint8_t *)".", (const uint8_t *)".", 1, pos, 3) == 4);
    /* last position, pattern longer than the input, empty pattern */
    CHECK(rn2_i2s_find(org, org, 6, (const uint8_t *)"AB", (const uint8_t *)"AB", 2, pos, 4) == 2);
    CHECK(rn2_i2s_find(org, org, 1, (const uint8_t *)"AB", (const uint8_t *)"AB", 2, pos, 4) == 0);
    CHECK(rn2_i2s_find(org, org, 8, org, org, 0, pos, 4) == 0);
}

static void fits_widths(void) {
    CHECK(rn2_i2s_fits(0x7f, 4, 1));
    CHECK(rn2_i2s_fits(0xff, 4, 1));        /* zero-extended */
    CHECK(rn2_i2s_fits(0xffffff80u, 4, 1)); /* sign-extended */
    CHECK(!rn2_i2s_fits(0xffffff7fu, 4, 1));
    CHECK(!rn2_i2s_fits(0x100, 4, 1));
    CHECK(rn2_i2s_fits(0x1234, 4, 2));
    CHECK(rn2_i2s_fits(~0ull, 8, 4));
    CHECK(rn2_i2s_fits(0x123456789abcdef0ull, 8, 8));
    CHECK(!rn2_i2s_fits(0x123456789abcdef0ull, 8, 4));
}

static void encode_endian(void) {
    uint8_t b[8];
    rn2_i2s_encode(b, 0x11223344, 4, 0);
    CHECK(!memcmp(b, "\x44\x33\x22\x11", 4));
    rn2_i2s_encode(b, 0x11223344, 4, 1);
    CHECK(!memcmp(b, "\x11\x22\x33\x44", 4));
    rn2_i2s_encode(b, 0xffffffffffffff80ull, 1, 0);
    CHECK(b[0] == 0x80);
}

int main(void) {
    RUN(find_needs_both_versions);
    RUN(fits_widths);
    RUN(encode_endian);
    return t_done("i2s");
}
