/*
 * Radon 2 — engine lifecycle: set-up, seeds, dry run, main loop, and the
 * per-execution "is this interesting?" decision.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/cov/bitmap.h"
#include "core/engine/engine.h"
#include "core/exec/setup.h"
#include "core/util/util.h"
#include "rn2/config.h"

static rn2_t *g_engine;

static void on_stop(int sig) {
    (void)sig;
    if (g_engine)
        g_engine->stop = 1;
}

static void die_hook(void) {
    rn2_tui_stop();
    if (g_engine) {
        rn2_target_stop(&g_engine->t);
        if (g_engine->cmp.argv)
            rn2_target_stop(&g_engine->cmp);
        if (g_engine->tracer.argv)
            rn2_target_stop(&g_engine->tracer);
    }
}

static int cmp_str(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* Sorted regular-file names of a directory (NULL-terminated). */
static char **list_files(const char *dir, uint32_t *count) {
    DIR *d = opendir(dir);
    if (!d)
        return NULL;
    char **v = NULL;
    uint32_t n = 0, cap = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.')
            continue;
        char *p = rn2_fmt("%s/%s", dir, de->d_name);
        struct stat st;
        if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) {
            if (n + 1 >= cap) {
                cap = cap ? cap * 2 : 64;
                v = rn2_realloc(v, cap * sizeof(char *));
            }
            v[n++] = rn2_strdup(de->d_name);
        }
        free(p);
    }
    closedir(d);
    if (v) {
        qsort(v, n, sizeof(char *), cmp_str);
        v[n] = NULL;
    }
    *count = n;
    return v;
}

static void free_list(char **v) {
    if (!v)
        return;
    for (char **p = v; *p; p++)
        free(*p);
    free(v);
}

/* Next free id in dir (highest id_N + 1); *found counts the id_ files, which
 * differs from it when files were removed or added by hand. */
static uint32_t max_id_in(const char *dir, uint32_t *found) {
    uint32_t n = 0, best = 0, cnt = 0;
    char **v = list_files(dir, &n);
    for (uint32_t i = 0; i < n; i++) {
        unsigned id;
        if (sscanf(v[i], "id_%u", &id) == 1) {
            cnt++;
            if (id + 1 > best)
                best = id + 1;
        }
    }
    free_list(v);
    if (found)
        *found = cnt;
    return best;
}

static void make_dirs(rn2_t *f) {
    f->out = rn2_fmt("%s/%s", f->out_root, f->name);
    char *queue = rn2_fmt("%s/queue", f->out);
    if (!f->resume && rn2_is_dir(queue)) {
        uint32_t n = 0;
        char **v = list_files(queue, &n);
        free_list(v);
        if (n)
            rn2_die("%s already holds a fuzzing session.\n"
                    "    Resume it with -i -, or choose another -o directory.",
                    f->out);
    }
    if (f->resume && !rn2_is_dir(queue))
        rn2_die("nothing to resume in %s (no queue/ directory)", f->out);
    const char *subs[] = {"queue", "crashes", "hangs", ".synced"};
    for (size_t i = 0; i < RN2_ARRAY_LEN(subs); i++) {
        char *p = rn2_fmt("%s/%s", f->out, subs[i]);
        if (rn2_mkdir_p(p) < 0)
            rn2_pdie("cannot create %s", p);
        free(p);
    }
    free(queue);

    char *lock = rn2_fmt("%s/.lock", f->out);
    f->lock_fd = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (f->lock_fd < 0 || flock(f->lock_fd, LOCK_EX | LOCK_NB) < 0)
        rn2_die("%s is in use by another rn2 instance", f->out);
    free(lock);
}

void rn2_engine_init(rn2_t *f, int argc, char **argv) {
    g_engine = f;
    rn2_die_hook = die_hook;
    rn2_bitmap_init();
    make_dirs(f);

    f->seed = rn2_rng_seed(&f->rng, f->seed);

    rn2_setup_opts_t so = {0};
    so.binary_mode = f->binary_mode;
    so.cur_input = rn2_fmt("%s/.cur_input", f->out);
    so.quiet = 0;
    rn2_target_prepare(&f->t, argc, argv, &so, &f->blocks);
    if (!f->t.cur_input) /* no @@: the target reads stdin */
        free((char *)so.cur_input);
    f->map_size = f->t.map_size;

    f->virgin = rn2_alloc(f->map_size);
    f->virgin_tmout = rn2_alloc(f->map_size);
    f->tmout_undo = rn2_alloc(f->map_size);
    f->virgin_crash = rn2_alloc(f->map_size);
    memset(f->virgin, 0xff, f->map_size);
    memset(f->virgin_tmout, 0xff, f->map_size);
    memset(f->virgin_crash, 0xff, f->map_size);
    f->var_bytes = rn2_alloc(f->map_size);
    f->first_trace = rn2_alloc(f->map_size);
    f->top_rated = rn2_alloc(f->map_size * sizeof(rn2_entry_t *));
    f->n_fuzz = rn2_alloc(RN2_N_FUZZ_SIZE * sizeof(uint32_t));
    f->in_buf = rn2_alloc(RN2_MAX_INPUT + 64);
    f->out_buf = rn2_alloc(RN2_MAX_INPUT + 64);
    f->aux_buf = rn2_alloc(RN2_MAX_INPUT + 64);

    char *cmd = rn2_fmt("%s/cmdline", f->out);
    FILE *fp = fopen(cmd, "w");
    if (fp) {
        for (char **a = f->t.argv; *a; a++)
            fprintf(fp, "%s\n", *a);
        fclose(fp);
    }
    free(cmd);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_stop;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    if (f->t.persistent)
        rn2_info("persistent mode detected (RN2_LOOP)");
    if (f->t.defer)
        rn2_info("deferred fork server detected (RN2_INIT)");
    if (f->t.shm_tc)
        rn2_info("shared-memory test cases detected (RN2_FUZZ_INIT)");

    rn2_target_start(&f->t);
    rn2_ok("fork server up (%s mode, map %u bytes, %s kernels)",
           f->binary_mode ? (f->t.static_bin ? "binary/static" : "binary/dynamic") : "source",
           f->map_size, rn2_bitmap_uses_avx2() ? "AVX2" : "scalar");

    if (f->cmp_path) {
        rn2_setup_opts_t co = {0};
        co.want_cmplog = 1;
        co.quiet = 1;
        co.cur_input = rn2_fmt("%s/.cur_input_cmp", f->out);
        char **cargv = rn2_alloc(((size_t)argc + 1) * sizeof(char *));
        memcpy(cargv, argv, (size_t)argc * sizeof(char *));
        cargv[0] = f->cmp_path;
        rn2_blocks_t none = {0};
        f->cmp.mem_limit_mb = f->t.mem_limit_mb;
        rn2_target_prepare(&f->cmp, argc, cargv, &co, &none);
        free(cargv);
        if (!f->cmp.cur_input)
            free((char *)co.cur_input);
        f->i2s_sites = rn2_alloc(RN2_CMP_SITES * sizeof(*f->i2s_sites));
        rn2_target_start(&f->cmp);
        rn2_ok("cmplog fork server up (%s)", f->cmp_path);
    }
    f->start_ms = rn2_now_ms();
}

/* ------------------------------------------------------------- seeds -- */

static void load_seeds(rn2_t *f) {
    if (f->resume) {
        char *qdir = rn2_fmt("%s/queue", f->out);
        uint32_t n = 0;
        char **v = list_files(qdir, &n);
        for (uint32_t i = 0; i < n; i++) {
            char *p = rn2_fmt("%s/%s", qdir, v[i]);
            unsigned id;
            rn2_entry_t *e = rn2_queue_add(f, NULL, 0, NULL, p);
            if (sscanf(v[i], "id_%u", &id) == 1)
                e->id = id;
            free(p);
        }
        free_list(v);
        f->next_id = max_id_in(qdir, NULL);
        free(qdir);
        char *cd = rn2_fmt("%s/crashes", f->out), *hd = rn2_fmt("%s/hangs", f->out);
        uint32_t ncrash = 0, nhang = 0;
        f->next_crash_id = max_id_in(cd, &ncrash);
        f->next_hang_id = max_id_in(hd, &nhang);
        f->unique_crashes = ncrash;
        f->unique_hangs = nhang;
        free(cd);
        free(hd);
        rn2_info("resuming %s: %u queue entries, %u crashes", f->out, f->qn, ncrash);
        return;
    }

    uint32_t n = 0;
    char **v = list_files(f->in_dir, &n);
    if (!v && !rn2_is_dir(f->in_dir))
        rn2_die("seed directory %s does not exist", f->in_dir);
    for (uint32_t i = 0; i < n; i++) {
        char *p = rn2_fmt("%s/%s", f->in_dir, v[i]);
        size_t len = 0;
        uint8_t *data = rn2_read_file(p, &len, 0);
        if (!data) {
            rn2_warn("cannot read seed %s", p);
        } else if (len > RN2_MAX_INPUT) {
            rn2_warn("seed %s is larger than %u bytes, skipped", p, RN2_MAX_INPUT);
        } else {
            char *tail = rn2_fmt("orig_%s", v[i]);
            for (char *c = tail; *c; c++)
                if (*c == '/' || *c == ':')
                    *c = '_';
            rn2_queue_add(f, data, (uint32_t)len, tail, NULL);
            free(tail);
        }
        free(data);
        free(p);
    }
    free_list(v);
    if (!f->qn) {
        static const uint8_t def[] = "RADON2\n";
        rn2_warn("no seeds in %s: starting from a generated seed", f->in_dir);
        rn2_queue_add(f, def, sizeof(def) - 1, "orig_auto", NULL);
    }
}

static void crash_kind(rn2_t *f, char *out, size_t cap) {
    if (f->t.last_signal)
        snprintf(out, cap, "sig_%02d", f->t.last_signal);
    else
        snprintf(out, cap, "exit_%d", f->t.last_exit);
}

static void save_crash_file(rn2_t *f, const uint8_t *buf, uint32_t len, const char *op) {
    if (!f->next_crash_id) {
        char *readme = rn2_fmt("%s/crashes/README.txt", f->out);
        FILE *fp = fopen(readme, "w");
        if (fp) {
            fprintf(fp, "Radon 2 crash corpus\n\nTarget command line:\n");
            for (char **a = f->t.argv; *a; a++)
                fprintf(fp, "  %s\n", *a);
            fprintf(fp, "\nFile names: id_<n>,sig_<signal>|exit_<code>,src_<parent>,op_<mutation>.\n"
                        "Reproduce: feed the file to the target exactly as rn2 did\n"
                        "(stdin, or in place of @@). Minimise with rn2-tmin.\n");
            fclose(fp);
        }
        free(readme);
    }
    char kind[32];
    crash_kind(f, kind, sizeof(kind));
    char *p = rn2_fmt("%s/crashes/id_%06u,%s,src_%06u,op_%s", f->out, f->next_crash_id++, kind,
                      f->cur_id, op);
    if (rn2_write_file(p, buf, len) < 0)
        rn2_pdie("cannot write %s", p);
    free(p);
}

/* Shortest first; stable for equal lengths (queue position breaks ties). */
static int cmp_entry_len(const void *a, const void *b) {
    const rn2_entry_t *x = *(rn2_entry_t *const *)a, *y = *(rn2_entry_t *const *)b;
    if (x->len != y->len)
        return x->len < y->len ? -1 : 1;
    return x->id < y->id ? -1 : x->id > y->id;
}

static void dry_run(rn2_t *f) {
    uint32_t good = 0;
    uint64_t max_us = 0, sum_us = 0;
    uint32_t saved_timeout = f->timeout_ms;
    f->timeout_ms = f->timeout_given ? f->timeout_ms : RN2_DRY_TIMEOUT_MS;
    f->stage = "dry run";
    f->cur_id = 0;
    f->cur_depth = 0;

    /* Binary mode reports each block once, to the first seed that reaches
     * it. Run the smallest seeds first so the cheap ones get the credit
     * (and the favored flag) rather than a big seed covering the same path;
     * source mode sees full traces and keeps the queue order. */
    rn2_entry_t **order = rn2_alloc((f->qn ? f->qn : 1) * sizeof(*order));
    memcpy(order, f->q, f->qn * sizeof(*order));
    if (f->binary_mode)
        qsort(order, f->qn, sizeof(*order), cmp_entry_len);

    for (uint32_t i = 0; i < f->qn && !f->stop; i++) {
        rn2_entry_t *e = order[i];
        if (!rn2_entry_load(e, f->in_buf)) {
            rn2_warn("cannot read %s", e->path);
            e->cal_failed = 1;
            continue;
        }
        rn2_fault_t fault = rn2_calibrate(f, e, f->in_buf, e->len, 0);
        const char *base = strrchr(e->path, '/') + 1;
        switch (fault) {
        case RN2_FAULT_NONE:
            rn2_update_bitmap_score(f, e);
            good++;
            sum_us += e->exec_us;
            if (e->exec_us > max_us)
                max_us = e->exec_us;
            break;
        case RN2_FAULT_TMOUT:
            rn2_warn("seed %s times out (%u ms), skipped", base, f->timeout_ms);
            break;
        case RN2_FAULT_CRASH:
            {
                char kind[32];
                crash_kind(f, kind, sizeof(kind));
                rn2_warn("seed %s crashes the target (%s); saved to crashes/, skipped", base, kind);
            }
            save_crash_file(f, f->in_buf, e->len, "seed");
            f->unique_crashes++;
            f->total_crashes++;
            break;
        default:
            rn2_die("fork server failed while running seed %s", base);
        }
    }
    free(order);
    if (f->stop)
        return;
    if (!good)
        rn2_die("no usable seed: every seed crashed or timed out");

    if (f->timeout_given) {
        f->timeout_ms = saved_timeout;
    } else {
        /* 5x the average seed (2-3x for slow targets), but at least the
         * slowest seed, rounded up to 20 ms: one slow seed no longer
         * stretches every timeout of the campaign. Same rule as AFL++. */
        uint64_t avg_us = sum_us / good;
        uint64_t ms = avg_us * (avg_us > 50000 ? 2 : avg_us > 10000 ? 3 : 5) / 1000;
        if (ms < (max_us + 999) / 1000)
            ms = (max_us + 999) / 1000;
        ms = (ms + RN2_TIMEOUT_MIN_MS - 1) / RN2_TIMEOUT_MIN_MS * RN2_TIMEOUT_MIN_MS;
        if (ms < RN2_TIMEOUT_MIN_MS)
            ms = RN2_TIMEOUT_MIN_MS;
        if (ms > RN2_TIMEOUT_MAX_MS)
            ms = RN2_TIMEOUT_MAX_MS;
        f->timeout_ms = (uint32_t)ms;
    }
    f->hang_timeout_ms = RN2_MAX(f->timeout_ms, RN2_TIMEOUT_MAX_MS);
    rn2_ok("%u/%u seeds ok, timeout %u ms%s, %u edges", good, f->qn, f->timeout_ms,
           f->timeout_given ? "" : " (auto)", rn2_count_non_ff(f->virgin, f->map_size));
    rn2_cull_queue(f);
}

/* ------------------------------------------------- interesting inputs -- */

static int crash_site_known(const rn2_t *f, uint64_t key) {
    for (uint32_t i = 0; i < f->n_crash_sites; i++)
        if (f->crash_sites[i] == key)
            return 1;
    return 0;
}

/* Like crash_site_known, and remember the site. */
static int crash_site_seen(rn2_t *f, uint64_t key) {
    if (crash_site_known(f, key))
        return 1;
    if (f->n_crash_sites == f->cap_crash_sites) {
        f->cap_crash_sites = f->cap_crash_sites ? f->cap_crash_sites * 2 : 64;
        f->crash_sites = rn2_realloc(f->crash_sites, f->cap_crash_sites * sizeof(uint64_t));
    }
    f->crash_sites[f->n_crash_sites++] = key;
    return 0;
}

/* Binary mode: the fuzzing fork server no longer traps on blocks seen before,
 * so its map says little about a crash or a hang. Run the input once more in
 * a second server whose traps all stay armed; the trace is in f->tracer.map. */
static rn2_fault_t trace_run(rn2_t *f, const uint8_t *buf, uint32_t len, uint32_t timeout_ms) {
    if (!f->tracer.argv) {
        rn2_target_clone_tracer(&f->tracer, &f->t);
        rn2_target_start(&f->tracer);
    }
    f->trace_execs++;
    return rn2_target_run(&f->tracer, buf, len, timeout_ms);
}

static int in_text(const rn2_target_t *t, uint64_t addr) {
    for (uint32_t i = 0; i < t->ntext; i++)
        if (addr >= t->text[i].lo && addr < t->text[i].hi)
            return 1;
    return 0;
}

static int binary_crash_is_new(rn2_t *f, const uint8_t *buf, uint32_t len) {
    uint64_t key = ((uint64_t)f->t.last_signal << 56) ^ f->t.crash_addr;
    /* A fault in the program's own code names the bug. abort() always dies
     * inside libc, a call through NULL at 0, and an exit code has no address
     * at all: tell those apart by the blocks that led there. */
    if (f->t.last_signal && f->t.last_signal != SIGABRT && in_text(&f->t, f->t.crash_addr))
        return !crash_site_seen(f, key);
    /* The very same stack was traced before: nothing new to learn. */
    uint64_t again = key ^ f->t.crash_stack;
    if (f->t.crash_stack && crash_site_known(f, again))
        return 0;
    if (trace_run(f, buf, len, f->hang_timeout_ms) == RN2_FAULT_CRASH) {
        if (f->t.crash_stack)
            crash_site_seen(f, again);
        return rn2_has_new_bits(f->virgin_crash, f->tracer.map, f->map_size) != 0;
    }
    return !crash_site_seen(f, key); /* did not crash again */
}

/* Start of the block holding addr, 0 if it is not in the program. */
static uint64_t block_of(const rn2_target_t *t, uint64_t addr) {
    if (!in_text(t, addr))
        return 0;
    uint32_t lo = 0, hi = t->nblocks;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (t->block_addr[mid] <= addr)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo ? t->block_addr[lo - 1] : 0;
}

static int binary_hang_is_new(rn2_t *f, const uint8_t *buf, uint32_t len) {
    /* Blocks still armed in the fuzzing server are new for certain. */
    int nb = rn2_has_new_bits(f->virgin_tmout, f->t.map, f->map_size) != 0;
    /* Stopped in the same block with the same stack: the same loop. */
    uint64_t where = block_of(&f->t, f->t.crash_addr) ^ f->t.crash_stack;
    uint64_t key = (0xffull << 56) ^ where;
    if (!nb && where && crash_site_known(f, key))
        return 0;
    /* A trace costs another timeout: ration them on targets that hang in
     * ever new places. A loop keeps coming back, so a skipped one is late. */
    uint64_t t0 = rn2_now_ms();
    if (!nb && f->hang_traces >= RN2_TRACE_HANGS &&
        f->hang_trace_ms * RN2_TRACE_HANG_SHARE > t0 - f->start_ms)
        return 0;
    rn2_fault_t fault = trace_run(f, buf, len, f->timeout_ms * 2); /* traps take time */
    f->hang_traces++;
    f->hang_trace_ms += rn2_now_ms() - t0;
    if (fault != RN2_FAULT_TMOUT)
        return nb || !f->unique_hangs;
    if (where)
        crash_site_seen(f, key);
    return rn2_has_new_bits(f->virgin_tmout, f->tracer.map, f->map_size) || nb;
}

static void add_entry(rn2_t *f, const uint8_t *buf, uint32_t len, const char *op, int nb,
                      uint32_t cal_timeout_ms) {
    char *tail = rn2_fmt("src_%06u,op_%s%s", f->cur_id, op, nb == 2 ? ",+cov" : "");
    rn2_entry_t *e = rn2_queue_add(f, buf, len, tail, NULL);
    free(tail);
    e->has_new_cov = nb == 2;
    uint32_t saved = f->timeout_ms;
    f->timeout_ms = cal_timeout_ms;
    if (rn2_calibrate(f, e, buf, len, f->binary_mode) == RN2_FAULT_NONE)
        rn2_update_bitmap_score(f, e);
    f->timeout_ms = saved;
}

int rn2_save_if_interesting(rn2_t *f, const uint8_t *buf, uint32_t len, rn2_fault_t fault,
                            const char *op) {
    uint8_t *map = f->t.map;

    if (fault == RN2_FAULT_NONE) {
        if (!f->binary_mode)
            rn2_classify(map, f->map_size);
        uint32_t ck = rn2_hash_map(map, f->map_size);
        f->last_cksum = ck;
        if (f->n_fuzz[ck % RN2_N_FUZZ_SIZE] < UINT32_MAX) /* saturate, never wrap to 0 */
            f->n_fuzz[ck % RN2_N_FUZZ_SIZE]++;
        int nb = rn2_has_new_bits(f->virgin, map, f->map_size);
        if (!nb)
            return 0;
        if (f->binary_mode)
            memcpy(f->first_trace, map, f->map_size);
        add_entry(f, buf, len, op, nb, f->timeout_ms);
        return 1;
    }

    /* Binary mode: the blocks this child reached are only on the fork
     * server's "found" list so far, still armed in the server itself. A
     * crash or hang never enters the queue, so drop the list: the traps stay
     * for the first input that reaches those blocks and finishes (it is the
     * one worth queueing). The coverage of a crash or hang therefore does
     * not count as seen. */
    if (f->binary_mode && f->t.trap)
        f->t.trap->found_count = 0;

    if (fault == RN2_FAULT_TMOUT) {
        f->total_tmouts++;
        uint32_t sites = f->n_crash_sites;
        if (f->binary_mode) {
            memcpy(f->tmout_undo, f->virgin_tmout, f->map_size);
            if (!binary_hang_is_new(f, buf, len))
                return 0;
        } else {
            rn2_classify(map, f->map_size);
            rn2_simplify(map, f->map_size);
            if (!rn2_has_new_bits(f->virgin_tmout, map, f->map_size))
                return 0;
        }
        if (f->hang_timeout_ms > f->timeout_ms) {
            uint64_t t0 = rn2_now_ms();
            rn2_fault_t again = rn2_target_run(&f->t, buf, len, f->hang_timeout_ms);
            if (f->binary_mode && again != RN2_FAULT_TMOUT) {
                /* Only slow. Forget the trace, or an endless loop in the same
                 * place would pass for this run and never be saved. */
                memcpy(f->virgin_tmout, f->tmout_undo, f->map_size);
                f->n_crash_sites = sites;
                f->hang_trace_ms += rn2_now_ms() - t0;
            }
            if (again == RN2_FAULT_CRASH) {
                if (f->binary_mode && f->t.trap)
                    f->t.trap->found_count = 0;
                fault = RN2_FAULT_CRASH;
                goto crash;
            }
            if (again == RN2_FAULT_NONE && f->binary_mode) {
                /* Slow but finite. In binary mode its blocks are now
                 * untrapped for good: it may be the only input that ever
                 * reports them, so queue it like any other. */
                int nb = rn2_has_new_bits(f->virgin, map, f->map_size);
                if (!nb)
                    return 0;
                memcpy(f->first_trace, map, f->map_size);
                add_entry(f, buf, len, op, nb, f->hang_timeout_ms);
                return 1;
            }
            if (again != RN2_FAULT_TMOUT)
                return 0;
            if (f->binary_mode && f->t.trap)
                f->t.trap->found_count = 0;
        }
        char *p = rn2_fmt("%s/hangs/id_%06u,src_%06u,op_%s", f->out, f->next_hang_id++, f->cur_id, op);
        if (rn2_write_file(p, buf, len) < 0)
            rn2_pdie("cannot write %s", p);
        free(p);
        f->unique_hangs++;
        f->last_hang_ms = rn2_now_ms();
        return 0;
    }

    if (fault == RN2_FAULT_CRASH) {
    crash:
        f->total_crashes++;
        if (f->binary_mode) {
            if (!binary_crash_is_new(f, buf, len))
                return 0;
        } else {
            rn2_classify(map, f->map_size);
            rn2_simplify(map, f->map_size);
            if (!rn2_has_new_bits(f->virgin_crash, map, f->map_size))
                return 0;
        }
        save_crash_file(f, buf, len, op);
        f->unique_crashes++;
        f->last_crash_ms = rn2_now_ms();
        if (f->exit_on_crash)
            f->stop = 1;
    }
    return 0;
}

/* --------------------------------------------------------- heartbeat -- */

void rn2_tick(rn2_t *f) {
    uint64_t now = rn2_now_ms();
    if (now - f->last_ui_ms >= RN2_UI_MS) {
        if (now > f->eps_last_ms) {
            double inst = (double)(f->t.execs - f->eps_last_execs) * 1000.0 / (double)(now - f->eps_last_ms);
            f->eps = f->eps ? f->eps * 0.75 + inst * 0.25 : inst;
        }
        f->eps_last_execs = f->t.execs;
        f->eps_last_ms = now;
        f->last_ui_ms = now;
        if (f->ui)
            rn2_tui_draw(f);
        if (f->pub)
            rn2_publish(f);
    }
    if (now - f->last_stats_ms >= RN2_STATS_MS) {
        f->last_stats_ms = now;
        rn2_write_stats(f, 0);
    }
    if ((f->max_time_ms && now - f->start_ms >= f->max_time_ms) ||
        (f->max_execs && f->t.execs >= f->max_execs))
        f->stop = 1;
}

int rn2_common_fuzz(rn2_t *f, uint8_t *buf, uint32_t len, const char *op) {
    if (len > RN2_MAX_INPUT)
        len = RN2_MAX_INPUT;
    rn2_fault_t fault = rn2_target_run(&f->t, buf, len, f->timeout_ms);
    f->last_fault = fault;
    if (f->stop)
        return 1;
    if (fault != RN2_FAULT_ERROR)
        rn2_save_if_interesting(f, buf, len, fault, op);
    f->stage_cur++;
    rn2_tick(f);
    return f->stop;
}

/* --------------------------------------------------------- main loop -- */

void rn2_engine_run(rn2_t *f) {
    load_seeds(f);
    dry_run(f);
    if (f->pub) { /* -j worker: the supervisor owns the terminal from now on */
        rn2_log_quiet = 1;
        f->pub->alive = 1;
        rn2_publish(f);
    }
    if (f->ui) {
        rn2_log_quiet = 1;
        rn2_tui_start();
    }
    uint64_t sync_ms = RN2_SYNC_MS;
    const char *se = getenv("RN2_SYNC_MS"); /* test knob */
    if (se && strtoull(se, NULL, 10) > 0)
        sync_ms = strtoull(se, NULL, 10);
    f->last_sync_ms = rn2_now_ms();

    uint32_t failed_in_row = 0;
    while (!f->stop) {
        rn2_cull_queue(f);
        if (f->cur >= f->qn) {
            f->cur = 0;
            f->queue_cycle++;
            /* splicing only pays off once plain havoc stops finding things */
            if (f->qn == f->qn_at_cycle_start)
                f->cycles_wo_finds++;
            else
                f->cycles_wo_finds = 0;
            f->qn_at_cycle_start = f->qn;
            if (f->cycles_wo_finds)
                f->use_splicing = 1;
        }
        rn2_entry_t *e = f->q[f->cur++];
        if (e->cal_failed) {
            /* Nothing left that can run: stop instead of spinning. */
            if (++failed_in_row >= f->qn)
                rn2_die("no queue entry can be run any more (all failed calibration)");
            continue;
        }
        failed_in_row = 0;

        /* The input-to-state stage runs ahead of the queue, and its finds tend
         * to take over their parent's favored spot. The parent still gets the
         * havoc pass it was picked for. */
        int owed = e->i2s_done && !e->was_fuzzed;
        if (owed) {
            /* no skipping */
        } else if (f->pending_favored) {
            if ((e->was_fuzzed || !e->favored) && rn2_r(f, 100) < 99)
                continue;
        } else if (!e->favored && f->qn > 10) {
            if (f->queue_cycle > 1 && !e->was_fuzzed) {
                if (rn2_r(f, 100) < 75)
                    continue;
            } else if (rn2_r(f, 100) < 95) {
                continue;
            }
        }

        rn2_i2s_pending(f);
        if (f->stop)
            break;
        rn2_fuzz_one(f, e);

        if (f->sync_enabled && rn2_now_ms() - f->last_sync_ms >= sync_ms) {
            rn2_sync(f);
            f->last_sync_ms = rn2_now_ms();
        }
    }
}

void rn2_engine_fini(rn2_t *f) {
    if (f->ui)
        rn2_tui_stop();
    rn2_log_quiet = 0;
    rn2_write_stats(f, 1);
    if (f->pub) {
        rn2_publish(f);
        f->pub->alive = 0;
    }
    rn2_target_stop(&f->t);
    if (f->cmp.argv)
        rn2_target_stop(&f->cmp);
    if (f->tracer.argv)
        rn2_target_stop(&f->tracer);
    rn2_die_hook = NULL;
}
