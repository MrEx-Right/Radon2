/*
 * rn2-cc / rn2-c++ — Radon 2 compiler driver.
 *
 * A drop-in replacement for gcc/g++ (or clang/clang++ via RN2_CC/RN2_CXX):
 *   CC=rn2-cc CXX=rn2-c++ ./configure && make
 *
 * It passes every user flag through untouched and adds:
 *   -B <libdir>/            the compiler runs our rn2-as as its assembler
 *   -fno-integrated-as      (clang only) force an external assembler
 *   -D__RN2_COMPILER=1 -I <incdir>   for <rn2.h> harness macros
 *   <libdir>/rn2-rt.o -Wl,-u,fork   when linking an executable, which also
 *                           exports the runtime symbols (rn2-rt.dynlist)
 *   <libdir>/rn2-rt-dso.o   when linking a shared library (weak fallbacks)
 *
 * RN2_CMPLOG=1 builds the companion binary for rn2 -c instead: no coverage,
 * but every comparison is logged (-fsanitize-coverage=trace-cmp, plus
 * -Wl,--wrap for memcmp() and friends, see src/rt/cmplog.c).
 *
 * Under clang, -flto is dropped: clang LTO generates code in the linker,
 * where rn2-as cannot instrument it.
 */
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "rn2/version.h"

static char root[PATH_MAX];

static void find_root(const char *argv0) {
    const char *env = getenv("RN2_PATH");
    if (env && *env) {
        snprintf(root, sizeof(root), "%s", env);
        return;
    }
    ssize_t n = readlink("/proc/self/exe", root, sizeof(root) - 1);
    if (n < 0) {
        snprintf(root, sizeof(root), "%s", argv0);
        n = (ssize_t)strlen(root);
    }
    root[n] = 0;
    for (int up = 0; up < 2; up++) { /* <root>/bin/rn2-cc -> <root> */
        char *s = strrchr(root, '/');
        if (s)
            *s = 0;
        else
            snprintf(root, sizeof(root), ".");
    }
}

static int has_arg(int argc, char **argv, const char *a) {
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], a))
            return 1;
    return 0;
}

/* Driver options whose value is the next argument (not an input file). */
static int takes_arg(const char *a) {
    static const char *opts[] = {
        "-o", "-x", "-MF", "-MT", "-MQ", "-include", "-imacros", "-isystem", "-idirafter",
        "-iquote", "-iprefix", "-iwithprefix", "-iwithprefixbefore", "-isysroot", "-I", "-L",
        "-l", "-D", "-U", "-u", "-z", "-T", "-B", "-Xlinker", "-Xassembler", "-Xpreprocessor",
        "-Xclang", "-target", "-aux-info", "--param", NULL};
    for (int i = 0; opts[i]; i++)
        if (!strcmp(a, opts[i]))
            return 1;
    return 0;
}

static int tok_is(const char *tok, size_t n, const char *s) {
    return strlen(s) == n && !memcmp(tok, s, n);
}

/* -Wl,...,-r,... or -Wl,--relocatable (any length: scanned in place) */
static int is_relocatable_wl(const char *a) {
    if (strncmp(a, "-Wl,", 4) != 0)
        return 0;
    for (const char *p = a + 4; *p;) {
        size_t n = strcspn(p, ",");
        if (tok_is(p, n, "-r") || tok_is(p, n, "--relocatable") || tok_is(p, n, "-i"))
            return 1;
        p += n;
        if (*p)
            p++;
    }
    return 0;
}

/* -flto, -flto=thin|full|auto|N, -ffat-lto-objects, -fno-lto ... */
static int is_lto_flag(const char *a) {
    return !strcmp(a, "-flto") || !strncmp(a, "-flto=", 6) ||
           !strcmp(a, "-ffat-lto-objects") || !strcmp(a, "-fno-fat-lto-objects") ||
           !strncmp(a, "-flto-jobs=", 11) || !strcmp(a, "-fwhole-program-vtables");
}

/* The user asked for a sanitizer (-fsanitize=...), so its runtime is wanted. */
static int has_sanitizer(int argc, char **argv) {
    for (int i = 1; i < argc; i++)
        if (!strncmp(argv[i], "-fsanitize=", 11))
            return 1;
    return 0;
}

/* Functions cmplog.c wraps. -fno-builtin keeps the compiler from expanding
 * the calls inline, where nothing would log them. */
static const char *const cmp_flags[] = {
    "-fno-builtin-memcmp",  "-fno-builtin-bcmp",        "-fno-builtin-strcmp",
    "-fno-builtin-strncmp", "-fno-builtin-strcasecmp",  "-fno-builtin-strncasecmp",
    "-fno-builtin-strstr",  "-fno-builtin-memmem",      NULL};
static const char *const cmp_wraps[] = {
    "-Wl,--wrap=memcmp",  "-Wl,--wrap=bcmp",       "-Wl,--wrap=strcmp",
    "-Wl,--wrap=strncmp", "-Wl,--wrap=strcasecmp", "-Wl,--wrap=strncasecmp",
    "-Wl,--wrap=strstr",  "-Wl,--wrap=memmem",     NULL};

int main(int argc, char **argv) {
    const char *base = strrchr(argv[0], '/');
    base = base ? base + 1 : argv[0];
    int cxx = strstr(base, "++") != NULL;

    if (argc >= 2 && (!strcmp(argv[1], "--rn2-version"))) {
        printf("%s %s\n", base, RN2_VERSION);
        return 0;
    }
    if (argc < 2) {
        fprintf(stderr,
                "%s %s — Radon 2 instrumenting compiler\n\n"
                "  Drop-in for %s: %s [compiler flags] files...\n"
                "  Env: RN2_CC / RN2_CXX   underlying compiler (default gcc / g++)\n"
                "       RN2_CMPLOG=1       build the comparison-logging binary for rn2 -c\n"
                "       RN2_INST_RATIO     percent of blocks to instrument (100)\n"
                "       RN2_SEED           mix into deterministic block ids\n"
                "       RN2_VERBOSE=1      print probe counts per object\n",
                base, RN2_VERSION, cxx ? "g++" : "gcc", base);
        return 1;
    }

    const char *compiler = getenv(cxx ? "RN2_CXX" : "RN2_CC");
    if (!compiler || !*compiler)
        compiler = cxx ? "g++" : "gcc";
    int clang = strstr(compiler, "clang") != NULL;

    const char *ce = getenv("RN2_CMPLOG");
    int cmplog = ce && *ce && strcmp(ce, "0") != 0;

    find_root(argv[0]);
    char libdir[PATH_MAX + 16], bflag[PATH_MAX + 32], incflag[PATH_MAX + 32],
        rtobj[PATH_MAX + 32], dsoobj[PATH_MAX + 32], cmpobj[PATH_MAX + 32], dynlist[PATH_MAX + 64];
    snprintf(libdir, sizeof(libdir), "%s/lib/rn2", root);
    snprintf(bflag, sizeof(bflag), "-B%s/", libdir);
    snprintf(incflag, sizeof(incflag), "-I%s/include/rn2", root);
    snprintf(rtobj, sizeof(rtobj), "%s/rn2-rt.o", libdir);
    snprintf(dsoobj, sizeof(dsoobj), "%s/rn2-rt-dso.o", libdir);
    snprintf(cmpobj, sizeof(cmpobj), "%s/rn2-rt-cmp.o", libdir);
    snprintf(dynlist, sizeof(dynlist), "-Wl,--dynamic-list=%s/rn2-rt.dynlist", libdir);

    if (access(rtobj, R_OK) != 0) {
        fprintf(stderr, "rn2-cc: runtime not found at %s (set RN2_PATH?)\n", rtobj);
        return 1;
    }

    /* Pure queries (-v, --version, -dumpmachine...) pass straight through. */
    int inputs = 0, compile_only = 0, shared = 0, partial = 0, is_static = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-c") || !strcmp(a, "-S") || !strcmp(a, "-E") ||
            !strcmp(a, "-M") || !strcmp(a, "-MM") || !strcmp(a, "-fsyntax-only"))
            compile_only = 1;
        else if (!strcmp(a, "-shared"))
            shared = 1;
        else if (!strcmp(a, "-static") || !strcmp(a, "-static-pie"))
            is_static = 1; /* no dynamic symbol table to export into */
        else if (!strcmp(a, "-r") || is_relocatable_wl(a))
            partial = 1; /* ld -r: the final link adds the runtime once */
        else if (takes_arg(a))
            i++;
        else if (a[0] != '-' || !strcmp(a, "-"))
            inputs++;
    }
    int linking = inputs > 0 && !compile_only && !partial && !shared;
    int linking_dso = inputs > 0 && !compile_only && !partial && shared;

    char **nargv = calloc((size_t)argc + 48, sizeof(char *));
    if (!nargv)
        return 1;
    int n = 0;
    nargv[n++] = (char *)compiler;
    for (int i = 1; i < argc; i++) {
        /* clang -flto writes LLVM bitcode and generates code inside the
         * linker, so the assembler (rn2-as) never runs and nothing gets
         * instrumented. Build clang LTO requests as regular objects. gcc's
         * LTO still goes through "as" at link time and is left alone, except
         * for cmplog builds: --wrap needs plain objects. */
        if ((clang || cmplog) && is_lto_flag(argv[i]))
            continue;
        nargv[n++] = argv[i];
    }
    if (inputs > 0) {
        if (cmplog) {
            /* clang only emits trace-cmp next to an edge instrumentation;
             * its guard callbacks are empty in cmplog.c. */
            nargv[n++] = clang ? "-fsanitize-coverage=trace-pc-guard,trace-cmp"
                               : "-fsanitize-coverage=trace-cmp";
            /* clang links its UBSan runtime for that flag. We bring all the
             * hooks ourselves, and in a static program that runtime jumps to
             * address 0 before main. */
            if (clang && !has_sanitizer(argc, argv))
                nargv[n++] = "-fno-sanitize-link-runtime";
            for (int i = 0; cmp_flags[i]; i++)
                nargv[n++] = (char *)cmp_flags[i];
        } else {
            nargv[n++] = bflag;
            if (clang)
                nargv[n++] = "-fno-integrated-as";
        }
        nargv[n++] = "-D__RN2_COMPILER=1";
        nargv[n++] = incflag;
        if (!has_arg(argc, argv, "-fno-omit-frame-pointer") &&
            !has_arg(argc, argv, "-fomit-frame-pointer"))
            nargv[n++] = "-fno-omit-frame-pointer"; /* better crash triage */
    }
    /* "-x none": a "-x c" given for stdin must not apply to our objects. */
    if (linking) {
        nargv[n++] = "-x";
        nargv[n++] = "none";
        nargv[n++] = rtobj;
        if (cmplog)
            nargv[n++] = cmpobj;
        nargv[n++] = "-Wl,-u,fork";
        if (!is_static)
            nargv[n++] = dynlist;
    }
    if (linking_dso) {
        nargv[n++] = "-x";
        nargv[n++] = "none";
        nargv[n++] = dsoobj;
        if (cmplog)
            nargv[n++] = cmpobj;
    }
    for (int i = 0; cmplog && (linking || linking_dso) && cmp_wraps[i]; i++)
        nargv[n++] = (char *)cmp_wraps[i];
    nargv[n] = NULL;

    if (getenv("RN2_VERBOSE")) {
        fprintf(stderr, "[rn2-cc]");
        for (int i = 0; i < n; i++)
            fprintf(stderr, " %s", nargv[i]);
        fputc('\n', stderr);
    }
    execvp(compiler, nargv);
    fprintf(stderr, "rn2-cc: cannot run %s: %s\n", compiler, strerror(errno));
    return 127;
}
