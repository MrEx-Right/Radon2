/*
 * Radon 2 — input-to-state stage (rn2 -c).
 *
 * Every new queue entry runs once in the cmplog binary, which records the
 * operands of its comparisons. An operand that shows up in the input is a
 * place the target compares: write the other operand there and the check
 * passes, however many bytes it covers.
 *
 * To tell real matches from chance ones, the entry is run a second time in a
 * "colorized" copy: as many bytes as possible replaced by random ones that
 * keep the same path. A position counts only if it holds the logged operand
 * in both versions.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/cov/bitmap.h"
#include "core/engine/engine.h"
#include "core/engine/i2s.h"
#include "core/util/util.h"
#include "rn2/config.h"

/* ------------------------------------------------------------- matching */

/* Positions of an n-byte pattern, required in both versions of the input. */
uint32_t rn2_i2s_find(const uint8_t *col, const uint8_t *org, uint32_t len, const uint8_t *pc,
                      const uint8_t *po, uint32_t n, uint32_t *pos, uint32_t max) {
    uint32_t k = 0;
    if (!n || n > len)
        return 0;
    for (uint32_t i = 0; i + n <= len; i++) {
        const uint8_t *h = memchr(col + i, pc[0], len - n + 1 - i);
        if (!h)
            break;
        i = (uint32_t)(h - col);
        if (memcmp(col + i, pc, n) || memcmp(org + i, po, n))
            continue;
        if (k == max)
            return max + 1; /* too common to mean anything */
        pos[k++] = i;
    }
    return k;
}

static uint64_t width_mask(unsigned w) { return w == 8 ? ~0ull : (1ull << (w * 8)) - 1; }

/* v (size bytes wide) can be the zero- or sign-extended form of w bytes. */
int rn2_i2s_fits(uint64_t v, unsigned size, unsigned w) {
    v &= width_mask(size);
    uint64_t low = v & width_mask(w);
    if (low == v)
        return 1;
    uint64_t high = width_mask(size) & ~width_mask(w);
    return (low >> (w * 8 - 1)) && (v & high) == high;
}

void rn2_i2s_encode(uint8_t *out, uint64_t v, unsigned w, int be) {
    for (unsigned i = 0; i < w; i++)
        out[be ? w - 1 - i : i] = (uint8_t)(v >> (8 * i));
}

/* ------------------------------------------------------------- the stage */

typedef struct {
    rn2_t *f;
    const uint8_t *org, *col; /* the entry and its colorized copy */
    uint32_t len;
    uint32_t left;            /* executions this entry may still spend */
    uint32_t finds;
    uint32_t cur_site;
    int placed;               /* the last operand was found in the input */
    uint64_t tried[RN2_I2S_TRIED]; /* hashes of patches already run */
} i2s_t;

/* The fast schedule takes energy from paths that were run often. Runs of this
 * stage mostly stay on known paths, its entry's own above all, and say nothing
 * about how worn out those are for havoc: take them back out of the count. */
static void uncount_run(rn2_t *f) {
    uint32_t *hits = &f->n_fuzz[f->last_cksum % RN2_N_FUZZ_SIZE];
    if (f->last_fault == RN2_FAULT_NONE && *hits > 1)
        --*hits;
}

/* Run the entry with [at, at+del) replaced by n bytes. 1: stop the stage. */
static int try_patch(i2s_t *s, uint32_t at, uint32_t del, const uint8_t *ins, uint32_t n) {
    rn2_t *f = s->f;
    if (at + del > s->len)
        del = s->len - at;
    uint32_t nlen = s->len - del + n;
    if (nlen > RN2_MAX_INPUT || (del == n && !memcmp(s->org + at, ins, n)))
        return 0;

    uint64_t h = 0xcbf29ce484222325ull ^ ((uint64_t)at << 32 | (del << 8) | n);
    for (uint32_t i = 0; i < n; i++)
        h = (h ^ ins[i]) * 0x100000001b3ull;
    h |= 1; /* 0 marks a free slot */
    uint64_t *slot = &s->tried[(h >> 20) % RN2_I2S_TRIED];
    if (*slot == h)
        return 0;
    *slot = h;

    if (!s->left)
        return 0;
    s->left--;
    memcpy(f->out_buf, s->org, at);
    memcpy(f->out_buf + at, ins, n);
    memcpy(f->out_buf + at + n, s->org + at + del, s->len - at - del);
    uint64_t before = f->qn + f->unique_crashes + f->unique_hangs;
    int stop = rn2_common_fuzz(f, f->out_buf, nlen, "i2s");
    f->i2s_execs++;
    if (f->qn + f->unique_crashes + f->unique_hangs != before) {
        s->finds++;
        f->i2s_finds++;
        f->i2s_sites[s->cur_site].hits++;
    } else {
        uncount_run(f);
    }
    return stop;
}

/* An integer operand read from the input: cur in the colorized run, was in
 * the original one. Put want (and its neighbours, for < and >) there. */
static int solve_int(i2s_t *s, uint64_t cur, uint64_t was, uint64_t want, unsigned size) {
    uint32_t pos[RN2_I2S_MAX_POS];
    uint8_t pc[8], po[8], out[8];

    for (unsigned w = size; w; w >>= 1) {
        if (!rn2_i2s_fits(cur, size, w) || !rn2_i2s_fits(was, size, w) ||
            !rn2_i2s_fits(want, size, w))
            continue;
        int found = 0;
        for (int be = 0; be < (w > 1 ? 2 : 1); be++) {
            rn2_i2s_encode(pc, cur, w, be);
            rn2_i2s_encode(po, was, w, be);
            uint32_t n = rn2_i2s_find(s->col, s->org, s->len, pc, po, w, pos, RN2_I2S_MAX_POS);
            if (n > RN2_I2S_MAX_POS)
                continue;
            for (uint32_t i = 0; i < n; i++) {
                found = s->placed = 1;
                for (int d = 0; d < 3; d++) {
                    rn2_i2s_encode(out, want + (d == 1) - (uint64_t)(d == 2), w, be);
                    if (try_patch(s, pos[i], w, out, w))
                        return 1;
                }
            }
        }
        if (found)
            return 0;
    }

    /* Numbers written as text: "123" parsed and compared as 123. */
    if (size >= 4) {
        char tc[24], to[24], tw[24];
        long long sc = size == 4 ? (int32_t)cur : (long long)cur;
        long long so = size == 4 ? (int32_t)was : (long long)was;
        long long sw = size == 4 ? (int32_t)want : (long long)want;
        int nc = snprintf(tc, sizeof(tc), "%lld", sc);
        int no = snprintf(to, sizeof(to), "%lld", so);
        if (nc != no)
            return 0;
        uint32_t n = rn2_i2s_find(s->col, s->org, s->len, (uint8_t *)tc, (uint8_t *)to,
                                  (uint32_t)nc, pos, RN2_I2S_MAX_POS);
        for (uint32_t i = 0; n <= RN2_I2S_MAX_POS && i < n; i++) {
            s->placed = 1;
            for (int d = 0; d < 3; d++) {
                int nw = snprintf(tw, sizeof(tw), "%lld",
                                  (long long)((uint64_t)sw + (d == 1) - (uint64_t)(d == 2)));
                if (try_patch(s, pos[i], (uint32_t)nc, (uint8_t *)tw, (uint32_t)nw))
                    return 1;
            }
        }
    }
    return 0;
}

/* A byte string from the input (cur / was, n bytes) compared with want. */
static int solve_str(i2s_t *s, const uint8_t *cur, uint32_t nc, const uint8_t *was, uint32_t no,
                     const uint8_t *want, uint32_t nw, unsigned flags, int cur_long) {
    uint32_t pos[RN2_I2S_MAX_POS], n = 0;
    uint8_t z[RN2_CMP_RTN_LEN + 1];
    if (!nc || !nw || nc != no)
        return 0;
    n = rn2_i2s_find(s->col, s->org, s->len, cur, was, nc, pos, RN2_I2S_MAX_POS);
    if (n > RN2_I2S_MAX_POS)
        return 0;

    /* The input ended inside the compared buffer: its tail matches the
     * start of the operand and the rest is the buffer's zero padding. */
    if (!n) {
        uint32_t real = nc;
        while (real && !cur[real - 1] && !was[real - 1])
            real--;
        if (real && real < nc && real <= s->len && !memcmp(s->col + s->len - real, cur, real) &&
            !memcmp(s->org + s->len - real, was, real)) {
            pos[0] = s->len - real;
            n = 1;
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        if (try_patch(s, pos[i], nw, want, nw)) /* overwrite */
            return 1;
        if ((flags & RN2_CMP_STR) && nw <= RN2_CMP_RTN_LEN) {
            memcpy(z, want, nw);
            z[nw] = 0;
            if (try_patch(s, pos[i], nw + 1, z, nw + 1)) /* and terminate */
                return 1;
        }
        if (nc != nw && !cur_long && try_patch(s, pos[i], nc, want, nw)) /* resize */
            return 1;
    }
    return 0;
}

/* ------------------------------------------------------------ recording */

typedef struct {
    uint32_t n_ins, n_rtn;
    struct rn2_cmp_ins *ins;
    struct rn2_cmp_rtn *rtn;
} log_copy_t;

/* Run buf in the cmplog binary and copy what it logged. */
static int record(rn2_t *f, const uint8_t *buf, uint32_t len, log_copy_t *out) {
    struct rn2_cmp_log *l = f->cmp.cmp;
    memset(l, 0, offsetof(struct rn2_cmp_log, ins));
    uint32_t tmo = f->timeout_given ? f->timeout_ms * 2 : RN2_MAX(f->timeout_ms * 5, 100u);
    rn2_fault_t fault = rn2_target_run(&f->cmp, buf, len, tmo);
    f->cmp_execs++;
    if (fault == RN2_FAULT_ERROR)
        return 0;
    /* A crash or timeout still logged everything up to that point. */
    out->n_ins = RN2_MIN(l->n_ins, RN2_CMP_MAX_INS);
    out->n_rtn = RN2_MIN(l->n_rtn, RN2_CMP_MAX_RTN);
    memcpy(out->ins, l->ins, out->n_ins * sizeof(*out->ins));
    memcpy(out->rtn, l->rtn, out->n_rtn * sizeof(*out->rtn));
    for (uint32_t i = 0; i < out->n_ins; i++) {
        struct rn2_cmp_ins *r = &out->ins[i];
        r->site %= RN2_CMP_SITES;
        if (r->size != 1 && r->size != 2 && r->size != 4 && r->size != 8)
            r->size = 1;
    }
    for (uint32_t i = 0; i < out->n_rtn; i++) {
        struct rn2_cmp_rtn *r = &out->rtn[i];
        r->site %= RN2_CMP_SITES;
        r->la = (uint8_t)RN2_MIN(r->la, RN2_CMP_RTN_LEN);
        r->lb = (uint8_t)RN2_MIN(r->lb, RN2_CMP_RTN_LEN);
    }
    return 1;
}

/* Replace as much of the entry as possible with random bytes while its path
 * stays the same. Unstable entries stay as they are. */
static void colorize(rn2_t *f, rn2_entry_t *e, const uint8_t *org, uint8_t *col, uint32_t len) {
    struct { uint32_t a, n; } todo[RN2_I2S_COLOR_EXECS + 2], r;
    uint32_t nt = 1, budget = RN2_MIN(len * 2, (uint32_t)RN2_I2S_COLOR_EXECS);
    uint32_t queued = f->qn;
    uint8_t *tmp = f->aux_buf;
    memcpy(col, org, len);
    if (e->var_behavior)
        return;
    todo[0].a = 0;
    todo[0].n = len;
    f->stage = "colorize";
    f->stage_cur = 0;
    f->stage_max = budget;
    while (nt && budget-- && !f->stop) {
        uint32_t big = 0; /* largest range first */
        for (uint32_t i = 1; i < nt; i++)
            if (todo[i].n > todo[big].n)
                big = i;
        r = todo[big];
        todo[big] = todo[--nt];
        memcpy(tmp, col, len);
        for (uint32_t i = 0; i < r.n; i++)
            tmp[r.a + i] ^= (uint8_t)(1 + rn2_r(f, 255));
        if (rn2_common_fuzz(f, tmp, len, "color"))
            return;
        f->i2s_execs++;
        if (f->qn == queued)
            uncount_run(f);
        queued = f->qn;
        if (f->last_fault == RN2_FAULT_NONE && f->last_cksum == e->cksum) {
            memcpy(col, tmp, len);
        } else if (r.n > 1) {
            uint32_t half = r.n / 2;
            todo[nt].a = r.a;
            todo[nt++].n = half;
            todo[nt].a = r.a + half;
            todo[nt++].n = r.n - half;
        }
    }
}

/* Constants the target compares with but that no input byte leads to (yet):
 * keep them for havoc. */
static void learn_token(rn2_t *f, const uint8_t *p, uint32_t n) {
    while (n && !p[n - 1])
        n--;
    if (n < 2 || f->auto_tokens >= RN2_I2S_MAX_TOKENS)
        return;
    int same = 1;
    for (uint32_t i = 1; i < n && same; i++)
        same = p[i] == p[0];
    if (same)
        return;
    uint32_t before = f->dict.n;
    rn2_dict_add(&f->dict, p, n);
    f->auto_tokens += f->dict.n - before;
}

/* Put every token learned from this entry at every offset once: whatever
 * wanted it is reachable from here. */
static int place_tokens(i2s_t *s, uint32_t first) {
    rn2_dict_t *d = &s->f->dict;
    for (uint32_t t = first; t < d->n; t++)
        for (uint32_t at = 0; at < s->len && s->left; at++)
            if (try_patch(s, at, d->tok[t].len, d->tok[t].data, d->tok[t].len))
                return 1;
    return 0;
}

/* A number the target wants from a part of the input we cannot point at,
 * e.g. text that is not a number yet: learn it as text and as raw bytes. */
static void learn_int(rn2_t *f, uint64_t v, unsigned size) {
    long long sv = size == 4 ? (int32_t)v : (long long)v;
    if (size < 4 || (sv > -256 && sv < 256))
        return;
    char text[24];
    int n = snprintf(text, sizeof(text), "%lld", sv);
    learn_token(f, (const uint8_t *)text, (uint32_t)n);
    uint8_t raw[8];
    rn2_i2s_encode(raw, v, size, 0);
    learn_token(f, raw, size);
}

/* Sites that were tried on many entries without a find rarely pay off. */
static int site_worn_out(rn2_t *f, uint32_t site) {
    rn2_i2s_site_t *st = &f->i2s_sites[site];
    return st->entries > RN2_I2S_SITE_TRIES && st->hits * 64 < st->entries && rn2_r(f, 16);
}

/* 1: the campaign is stopping. */
int rn2_i2s_stage(rn2_t *f, rn2_entry_t *e, const uint8_t *org, uint32_t len) {
    if (!f->cmp.argv || e->i2s_done)
        return 0;
    e->i2s_done = 1;
    if (!len || len > RN2_I2S_MAX_LEN || e->cal_failed)
        return 0;
    f->cur_id = e->id;
    f->cur_depth = e->depth;

    static log_copy_t lo, lc; /* original and colorized run */
    static i2s_t s;
    static uint8_t *col;
    static uint32_t *head_i, *head_r, *next_i, *next_r;
    static uint8_t *rank_i, *rank_r;
    if (!col) {
        col = rn2_alloc(RN2_I2S_MAX_LEN);
        lo.ins = rn2_alloc(RN2_CMP_MAX_INS * sizeof(*lo.ins));
        lc.ins = rn2_alloc(RN2_CMP_MAX_INS * sizeof(*lc.ins));
        lo.rtn = rn2_alloc(RN2_CMP_MAX_RTN * sizeof(*lo.rtn));
        lc.rtn = rn2_alloc(RN2_CMP_MAX_RTN * sizeof(*lc.rtn));
        head_i = rn2_alloc(RN2_CMP_SITES * sizeof(uint32_t));
        head_r = rn2_alloc(RN2_CMP_SITES * sizeof(uint32_t));
        next_i = rn2_alloc(RN2_CMP_MAX_INS * sizeof(uint32_t));
        next_r = rn2_alloc(RN2_CMP_MAX_RTN * sizeof(uint32_t));
        rank_i = rn2_alloc(RN2_CMP_MAX_INS);
        rank_r = rn2_alloc(RN2_CMP_MAX_RTN);
    }

    if (!record(f, org, len, &lo) || !(lo.n_ins | lo.n_rtn))
        return f->stop;
    colorize(f, e, org, col, len);
    if (f->stop)
        return 1;
    if (!record(f, col, len, &lc))
        return f->stop;

    memset(&s, 0, sizeof(s));
    s.f = f;
    s.org = org;
    s.col = col;
    s.len = len;
    s.left = RN2_I2S_MAX_EXECS;
    uint32_t known = f->dict.n;
    f->stage = "input-to-state";
    f->stage_cur = 0;
    f->stage_max = RN2_I2S_MAX_EXECS;

    /* Patches go into the original entry, so the value to write is the one the
     * original run compared with: when both sides come from the input, the
     * colorized run saw random bytes on the other side.
     *
     * Chain the original run's records per site (index + 1, 0 ends). */
    memset(head_i, 0, RN2_CMP_SITES * sizeof(uint32_t));
    memset(head_r, 0, RN2_CMP_SITES * sizeof(uint32_t));
    for (uint32_t i = 0; i < lo.n_ins; i++) {
        next_i[i] = head_i[lo.ins[i].site];
        head_i[lo.ins[i].site] = i + 1;
    }
    for (uint32_t i = 0; i < lo.n_rtn; i++) {
        next_r[i] = head_r[lo.rtn[i].site];
        head_r[lo.rtn[i].site] = i + 1;
    }

    /* Rank records within their site: every site gets its turn before a
     * loop's later iterations do. */
    static uint8_t per_site[RN2_CMP_SITES];
    memset(per_site, 0, sizeof(per_site));
    uint32_t ranks = 0;
    for (uint32_t i = 0; i < lc.n_rtn; i++) {
        uint32_t site = lc.rtn[i].site;
        if (!per_site[site])
            f->i2s_sites[site].entries++;
        rank_r[i] = per_site[site]++;
        ranks = RN2_MAX(ranks, rank_r[i] + 1u);
    }
    for (uint32_t i = 0; i < lc.n_ins; i++) {
        uint32_t site = lc.ins[i].site;
        if (!per_site[site])
            f->i2s_sites[site].entries++;
        rank_i[i] = per_site[site]++;
        ranks = RN2_MAX(ranks, rank_i[i] + 1u);
    }

    for (uint32_t rank = 0; rank < ranks && s.left; rank++) {
        for (uint32_t i = 0; i < lc.n_rtn && s.left; i++) {
            const struct rn2_cmp_rtn *c = &lc.rtn[i], *o = NULL;
            if (rank_r[i] != rank || site_worn_out(f, c->site))
                continue;
            for (uint32_t j = head_r[c->site]; j && !o; j = next_r[j - 1])
                if (lo.rtn[j - 1].nth == c->nth)
                    o = &lo.rtn[j - 1];
            if (!o)
                continue;
            s.cur_site = c->site;
            int long_a = !!(c->flags & RN2_CMP_LONG_A), long_b = !!(c->flags & RN2_CMP_LONG_B);
            int const_a = c->la == o->la && !memcmp(c->a, o->a, c->la);
            int const_b = c->lb == o->lb && !memcmp(c->b, o->b, c->lb);
            uint32_t la = c->la, lb = c->lb;
            if (c->flags & RN2_CMP_SEARCH) /* the haystack's start is enough */
                la = RN2_MIN(la, lb);
            if (solve_str(&s, c->a, la, o->a, RN2_MIN(o->la, la), o->b, o->lb, c->flags, long_a))
                goto out;
            if (!(c->flags & RN2_CMP_SEARCH) &&
                solve_str(&s, c->b, lb, o->b, o->lb, o->a, o->la, c->flags, long_b))
                goto out;
            if (const_b)
                learn_token(f, c->b, lb);
            else if (const_a && !(c->flags & RN2_CMP_SEARCH))
                learn_token(f, c->a, la);
        }
        for (uint32_t i = 0; i < lc.n_ins && s.left; i++) {
            const struct rn2_cmp_ins *c = &lc.ins[i], *o = NULL;
            if (rank_i[i] != rank || site_worn_out(f, c->site))
                continue;
            for (uint32_t j = head_i[c->site]; j && !o; j = next_i[j - 1])
                if (lo.ins[j - 1].nth == c->nth)
                    o = &lo.ins[j - 1];
            if (!o || o->size != c->size)
                continue;
            s.cur_site = c->site;
            s.placed = 0;
            if (solve_int(&s, c->b, o->b, o->a, c->size))
                goto out;
            if (!s.placed && (c->flags & RN2_CMP_CONST_A))
                learn_int(f, c->a, c->size);
            if (!(c->flags & RN2_CMP_CONST_A) && solve_int(&s, c->a, o->a, o->b, c->size))
                goto out;
        }
    }
    if (len <= RN2_I2S_PLACE_LEN)
        place_tokens(&s, known);
out:
    return f->stop;
}

void rn2_i2s_pending(rn2_t *f) {
    if (!f->cmp.argv)
        return;
    /* New entries keep turning up while this runs; the share of executions
     * it may use keeps havoc going. */
    for (uint32_t i = 0; i < f->qn && !f->stop; i++) {
        rn2_entry_t *e = f->q[i];
        if (!e->favored || e->i2s_done || e->cal_failed)
            continue;
        if (f->i2s_execs * RN2_I2S_SHARE > f->t.execs)
            return;
        if (rn2_entry_load(e, f->in_buf))
            rn2_i2s_stage(f, e, f->in_buf, e->len);
        rn2_cull_queue(f);
    }
}
