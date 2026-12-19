#include "bin/cfg.h"

#include <stdlib.h>
#include <string.h>

#include "bin/x86dec.h"
#include "core/util/util.h"

typedef struct {
    uint64_t *v;
    uint32_t n, cap;
} vec_t;

static void push(vec_t *v, uint64_t x) {
    if (v->n == v->cap) {
        v->cap = v->cap ? v->cap * 2 : 1024;
        v->v = rn2_realloc(v->v, v->cap * sizeof(uint64_t));
    }
    v->v[v->n++] = x;
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

/* First function starting at or after a (n if none). */
static uint32_t lower_bound(const rn2_func_t *f, uint32_t n, uint64_t a) {
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (f[mid].start < a)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

/* a starts a function that may carry traps. */
static int is_func_start(const rn2_func_t *f, const uint8_t *bad, uint32_t n, uint64_t a) {
    uint32_t i = lower_bound(f, n, a);
    return i < n && f[i].start == a && !bad[i];
}

typedef struct {
    uint32_t off; /* offset in function */
    uint8_t len, kind;
    int64_t rel;
} insn_t;

/* Linear sweep of [start, start+size). Returns instruction count, or -1. */
static int sweep(const rn2_elf_t *e, uint64_t start, uint64_t size, insn_t **buf, uint32_t *cap,
                 uint8_t **is_start, uint32_t *scap) {
    size_t avail;
    const uint8_t *p = rn2_elf_ptr(e, start, &avail);
    if (!p || avail < size)
        return -1;
    if (*scap < size) {
        *scap = (uint32_t)size;
        *is_start = rn2_realloc(*is_start, size);
    }
    memset(*is_start, 0, size);
    uint32_t n = 0;
    uint64_t off = 0;
    while (off < size) {
        rn2_x86_insn_t ins;
        int len = rn2_x86_decode(p + off, (size_t)(size - off), &ins);
        if (len <= 0)
            return -1;
        if (n == *cap) {
            *cap = *cap ? *cap * 2 : 4096;
            *buf = rn2_realloc(*buf, *cap * sizeof(insn_t));
        }
        (*buf)[n++] = (insn_t){(uint32_t)off, (uint8_t)len, ins.kind, ins.rel};
        (*is_start)[off] = 1;
        off += (uint64_t)len;
    }
    return off == size ? (int)n : -1;
}

int rn2_cfg_build(const rn2_elf_t *e, rn2_blocks_t *out) {
    memset(out, 0, sizeof(*out));
    rn2_func_t *f = NULL;
    uint32_t nf = 0;
    rn2_elf_functions(e, &f, &nf);

    vec_t blocks = {0};
    insn_t *ins = NULL;
    uint32_t icap = 0, scap = 0;
    uint8_t *is_start = NULL;
    int entry_covered = 0;

    /* A function (symbol or FDE) that starts inside an instruction of a
     * function that decodes cleanly is bogus or deliberately overlapping:
     * a trap at its start would land in the middle of the other function's
     * instruction (an immediate, a displacement) and corrupt it. */
    uint8_t *bad = rn2_alloc(nf ? nf : 1);
    for (uint32_t fi = 0; fi < nf; fi++) {
        uint64_t start = f[fi].start, size = f[fi].size;
        if (sweep(e, start, size, &ins, &icap, &is_start, &scap) < 0)
            continue;
        for (uint32_t j = fi + 1; j < nf && f[j].start - start < size; j++)
            if (f[j].start > start && !is_start[f[j].start - start])
                bad[j] = 1;
    }

    for (uint32_t fi = 0; fi < nf; fi++) {
        uint64_t start = f[fi].start, size = f[fi].size, end = start + size;
        out->funcs++;
        if (e->entry >= start && e->entry < end)
            entry_covered = 1;
        if (bad[fi]) {
            out->funcs_unsafe++;
            continue;
        }

        int n = sweep(e, start, size, &ins, &icap, &is_start, &scap);
        if (n < 0) {
            out->funcs_unsafe++;
            rn2_x86_insn_t one;
            size_t avail;
            const uint8_t *p = rn2_elf_ptr(e, start, &avail);
            if (p && rn2_x86_decode(p, avail, &one) > 0)
                push(&blocks, start);
            continue;
        }

        push(&blocks, start);
        for (int k = 0; k < n; k++) {
            uint64_t at = start + ins[k].off;
            uint64_t next = at + ins[k].len;
            uint8_t kind = ins[k].kind;

            if (kind == RN2_X86_JCC || kind == RN2_X86_JMP) {
                uint64_t t = next + (uint64_t)ins[k].rel;
                if (t >= start && t < end) {
                    if (is_start[t - start])
                        push(&blocks, t);
                } else if (is_func_start(f, bad, nf, t)) {
                    push(&blocks, t);
                }
                if (kind == RN2_X86_JCC && next < end)
                    push(&blocks, next);
            }
            /* After an unconditional transfer the next real instruction can
             * only be reached as a branch target (e.g. a jump-table case). */
            if (kind == RN2_X86_JMP || kind == RN2_X86_JMP_IND || kind == RN2_X86_RET ||
                kind == RN2_X86_STOP) {
                int j = k + 1;
                while (j < n && (ins[j].kind == RN2_X86_NOP || ins[j].kind == RN2_X86_STOP))
                    j++;
                if (j < n)
                    push(&blocks, start + ins[j].off);
            }
        }
    }

    if (!entry_covered) {
        rn2_x86_insn_t one;
        size_t avail;
        const uint8_t *p = rn2_elf_ptr(e, e->entry, &avail);
        if (p && rn2_x86_decode(p, avail, &one) > 0)
            push(&blocks, e->entry);
    }

    free(ins);
    free(is_start);
    free(bad);
    free(f);

    if (blocks.n) {
        qsort(blocks.v, blocks.n, sizeof(uint64_t), cmp_u64);
        uint32_t w = 0;
        for (uint32_t i = 0; i < blocks.n; i++)
            if (!w || blocks.v[w - 1] != blocks.v[i])
                blocks.v[w++] = blocks.v[i];
        blocks.n = w;
    }

    /* A block that starts with the target's own int3 cannot carry a trap:
     * restoring the "original" byte would plant the same int3 again. */
    out->orig = rn2_alloc(blocks.n ? blocks.n : 1);
    uint32_t w = 0;
    for (uint32_t i = 0; i < blocks.n; i++) {
        const uint8_t *p = rn2_elf_ptr(e, blocks.v[i], NULL);
        if (!p || *p == 0xCC)
            continue;
        blocks.v[w] = blocks.v[i];
        out->orig[w++] = *p;
    }
    out->addr = blocks.v;
    out->n = w;

    out->ntext = 0;
    for (int i = 0; i < e->nseg && out->ntext < RN2_TRAP_MAX_TEXT; i++) {
        if (!e->seg[i].exec)
            continue;
        out->text[out->ntext].lo = e->seg[i].vaddr;
        out->text[out->ntext].hi = e->seg[i].vaddr + e->seg[i].memsz;
        out->ntext++;
    }
    return 0;
}

void rn2_blocks_free(rn2_blocks_t *b) {
    free(b->addr);
    free(b->orig);
    memset(b, 0, sizeof(*b));
}
