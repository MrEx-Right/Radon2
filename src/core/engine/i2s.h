/* Radon 2 — input-to-state stage: replay logged comparison operands. */
#ifndef RN2_I2S_H
#define RN2_I2S_H

#include <stdint.h>

#define RN2_I2S_MAX_LEN 65536u   /* longer entries skip the stage */
#define RN2_I2S_MAX_EXECS 1024u  /* patches run per entry */
#define RN2_I2S_COLOR_EXECS 128  /* runs spent on colorizing an entry */
#define RN2_I2S_MAX_POS 6u       /* operands found more often are noise */
#define RN2_I2S_TRIED 4096u
#define RN2_I2S_SHARE 3u         /* at most one run in this many goes to waiting entries */
#define RN2_I2S_SITE_TRIES 24u   /* entries before a fruitless site is rationed */
#define RN2_I2S_MAX_TOKENS 128u  /* learned dictionary tokens */
#define RN2_I2S_PLACE_LEN 256u   /* try new tokens at every offset up to this length */

/* Exposed for unit tests. */
uint32_t rn2_i2s_find(const uint8_t *col, const uint8_t *org, uint32_t len, const uint8_t *pc,
                      const uint8_t *po, uint32_t n, uint32_t *pos, uint32_t max);
int rn2_i2s_fits(uint64_t v, unsigned size, unsigned w);
void rn2_i2s_encode(uint8_t *out, uint64_t v, unsigned w, int be);

#endif
