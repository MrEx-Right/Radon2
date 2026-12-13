#!/usr/bin/env bash
# Radon 2 — end-to-end scenarios.  usage: tests/run.sh <build dir> [filter]
#
# Every scenario runs rn2 with -q and a time limit, then checks the output
# directory for the expected result (crash found, hang found, no false
# positives, ...). A failing scenario prints its rn2 log.
set -u

BUILD=$(cd "${1:-build}" && pwd)
FILTER=${2:-}
BIN=$BUILD/bin
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=$ROOT/tests/targets
W=$(mktemp -d "${TMPDIR:-/tmp}/rn2-e2e.XXXXXX")
[ -n "${KEEP:-}" ] || trap 'rm -rf "$W"' EXIT
export PATH=$BIN:$PATH

pass=0
fail=0
skip=0
failed=()

c_red=$'\e[1;31m' c_grn=$'\e[1;32m' c_yel=$'\e[1;33m' c_rst=$'\e[0m'
[ -t 1 ] || { c_red= c_grn= c_yel= c_rst=; }

ok() { pass=$((pass + 1)); printf '  %sPASS%s %-30s %4ss\n' "$c_grn" "$c_rst" "$CUR" $(($(date +%s) - T0)); }
bad() {
    fail=$((fail + 1))
    failed+=("$CUR")
    printf '  %sFAIL%s %s: %s\n' "$c_red" "$c_rst" "$CUR" "$1"
    [ -n "${LOG:-}" ] && [ -f "$LOG" ] && sed 's/^/        | /' "$LOG" | tail -25
}
skipped() { skip=$((skip + 1)); printf '  %sSKIP%s %s: %s\n' "$c_yel" "$c_rst" "$CUR" "$1"; }

# scenario <name>: returns 1 (skip) unless the filter matches
scenario() {
    CUR=$1
    T0=$(date +%s)
    LOG=
    [ -z "$FILTER" ] || [[ $CUR == *$FILTER* ]]
}

seeds() { # seeds <dir> <content>...
    local d=$1 i=0
    shift
    mkdir -p "$d"
    for s in "$@"; do
        printf '%s' "$s" >"$d/s$i"
        i=$((i + 1))
    done
}

# fuzz <tag> <seconds> <rn2 args...> -- <target...>; output in $W/<tag>
fuzz() {
    local tag=$1 secs=$2
    shift 2
    OUT=$W/out-$tag
    LOG=$W/$tag.log
    rm -rf "$OUT"
    timeout $((secs + 60)) rn2 -q -V "$secs" -o "$OUT" "$@" >"$LOG" 2>&1
    RC=$?
}

count() { find "$1" -maxdepth 1 -type f -name 'id_*' 2>/dev/null | wc -l; }
crashes() { count "$OUT/${INST:-main}/crashes"; }
hangs() { count "$OUT/${INST:-main}/hangs"; }
queue() { count "$OUT/${INST:-main}/queue"; }
has_sig() { ls "$OUT/${INST:-main}/crashes" 2>/dev/null | grep -q "sig_$1"; }
has_sig_or() { ls "$OUT/${INST:-main}/crashes" 2>/dev/null | grep -q "$1"; }

build() { # build <out> <rn2-cc args...>
    local out=$1
    shift
    LOG=$W/build-$(basename "$out").log
    "$@" -o "$out" >"$LOG" 2>&1 || { bad "build failed: $*"; return 1; }
}

echo "Radon 2 end-to-end tests ($($BIN/rn2 --version))"
echo "  work dir: $W"

# ------------------------------------------------------------- toolchain --
if scenario version; then
    v=$(rn2 --version)
    [[ $v == "rn2 2.0.0"* ]] && ok || bad "unexpected version '$v'"
fi

if scenario switch-jumptable; then
    good=1
    for o in -O0 -O2 -O3; do
        build "$W/sw$o" rn2-cc $o "$SRC/switch.c" || { good=0; break; }
        got=$(for i in 0 3 6 9; do echo $i | "$W/sw$o"; done | tr '\n' ' ')
        [ "$got" = "10 40 70 -1 " ] || { good=0; bad "$o printed '$got'"; break; }
    done
    [ $good = 1 ] && ok
fi

for t in magic hang signals file persist persist_stdin unlink; do
    build "$W/$t" rn2-cc -O2 -g "$SRC/$t.c" || true
done
build "$W/sw" rn2-cc -O2 "$SRC/switch.c" || true

if scenario cxx-build; then
    if build "$W/cxx" rn2-c++ -O2 "$SRC/cxx.cc"; then
        out=$(printf 'hello' | "$W/cxx"; echo "rc=$?")
        [ "$out" = "rc=0" ] && ok || bad "C++ target misbehaves: $out"
    fi
fi

if scenario multi-make; then
    rm -rf "$W/multi" && cp -r "$SRC/multi" "$W/multi"
    LOG=$W/multi-build.log
    if make -C "$W/multi" CC=rn2-cc >"$LOG" 2>&1 && [ -x "$W/multi/prog" ]; then
        ok
    else
        bad "make CC=rn2-cc failed"
    fi
fi

if scenario clang; then
    if command -v clang >/dev/null; then
        if RN2_CC=clang build "$W/sw-clang" rn2-cc -O2 "$SRC/switch.c"; then
            got=$(echo 3 | "$W/sw-clang")
            [ "$got" = 40 ] && ok || bad "clang build printed '$got'"
        fi
    else
        skipped "clang not installed"
    fi
fi

if scenario as-recursion; then
    # rn2's libdir on PATH makes "as" resolve to rn2-as itself.
    LOG=$W/asrec.log
    echo 'int f(void) { return 1; }' >"$W/asrec.c"
    (ulimit -u 2000 2>/dev/null; PATH=$BUILD/lib/rn2:$PATH timeout 60 rn2-cc -c "$W/asrec.c" -o "$W/asrec.o") >"$LOG" 2>&1
    grep -q "recursion detected" "$LOG" && ok || bad "rn2-as did not stop its own recursion"
fi

if scenario cc-stdin; then
    LOG=$W/ccstdin.log
    if printf 'int main(void) { volatile int x = 0; if (x) return 1; return 0; }\n' |
        RN2_VERBOSE=1 rn2-cc -x c - -o "$W/ccstdin" >"$LOG" 2>&1 && "$W/ccstdin" &&
        grep -q '\[rn2-as\] [1-9][0-9]* edge probes' "$LOG"; then ok; else
        bad "source from stdin not built or not instrumented"
    fi
fi

if scenario cc-lto; then
    LOG=$W/cclto.log
    if RN2_VERBOSE=1 rn2-cc -O2 -flto "$SRC/magic.c" -o "$W/lto" >"$LOG" 2>&1 &&
        grep -q '\[rn2-as\] [1-9][0-9]* edge probes' "$LOG"; then ok; else
        bad "-flto build not instrumented"
    fi
fi

if scenario cc-shared; then
    LOG=$W/shlib.log
    d=$W/shlib
    mkdir -p "$d"
    if rn2-cc -O1 -shared -fPIC -Wl,-z,defs "$SRC/shlib/lib.c" -o "$d/libt.so" >"$LOG" 2>&1 &&
        rn2-cc -O1 "$SRC/shlib/main.c" -L"$d" -lt -Wl,-rpath,"$d" -o "$d/prog" >>"$LOG" 2>&1 &&
        gcc -O1 "$SRC/shlib/main.c" -L"$d" -lt -Wl,-rpath,"$d" -o "$d/plain" >>"$LOG" 2>&1; then
        printf AB >"$d/ab"
        printf xx >"$d/xx"
        rn2-showmap -q -i "$d/ab" -o "$d/m-ab" -- "$d/prog" >>"$LOG" 2>&1
        rn2-showmap -q -i "$d/xx" -o "$d/m-xx" -- "$d/prog" >>"$LOG" 2>&1
        if ! echo AB | "$d/plain" >>"$LOG" 2>&1; then bad "an uninstrumented program cannot load the library"
        elif [ ! -s "$d/m-ab" ] || cmp -s "$d/m-ab" "$d/m-xx"; then bad "library edges missing from the map"
        else ok; fi
    else
        bad "shared library build failed"
    fi
fi

if scenario harness-macros; then
    LOG=$W/args.log
    : >"$LOG"
    good=1
    compilers="rn2-cc gcc"
    command -v clang >/dev/null && compilers="$compilers rn2-cc:clang clang"
    for c in $compilers; do
        cc=${c%%:*}
        under=
        [ "$c" != "$cc" ] && under=${c#*:}
        RN2_CC=$under $cc -O2 -Wall -Wextra -Werror -Wpedantic -I"$ROOT/include/rn2" \
            "$SRC/fuzz_args.c" -o "$W/args" >>"$LOG" 2>&1 || { good=0; bad "$c: build failed"; break; }
        RN2_CC=$under $cc -O2 -Wall -Wextra -Werror -Wpedantic -I"$ROOT/include/rn2" \
            -c "$SRC/persist.c" -o "$W/args-persist.o" >>"$LOG" 2>&1 || { good=0; bad "$c: RN2_LOOP is not -Wpedantic clean"; break; }
        out=$(printf hello | "$W/args")
        [ "$out" = "1 5 5" ] || { good=0; bad "$c: printed '$out', expected '1 5 5'"; break; }
    done
    [ $good = 1 ] && ok
fi

if scenario showmap-deterministic; then
    printf 'RN' >"$W/sm.in"
    LOG=$W/showmap.log
    rn2-showmap -q -i "$W/sm.in" -o "$W/sm1" -- "$W/magic" 2>"$LOG"
    rn2-showmap -q -i "$W/sm.in" -o "$W/sm2" -- "$W/magic" 2>>"$LOG"
    if [ -s "$W/sm1" ] && cmp -s "$W/sm1" "$W/sm2"; then ok; else bad "maps differ or empty"; fi
fi

# ---------------------------------------------------------------- engine --
if scenario no-false-crash; then
    seeds "$W/in-sw" 3 7
    fuzz sw 5 -i "$W/in-sw" -- "$W/sw"
    if [ $RC -ne 0 ]; then bad "rn2 exit $RC"
    elif [ "$(crashes)" -ne 0 ] || [ "$(hangs)" -ne 0 ]; then bad "false positives"
    elif [ "$(queue)" -lt 2 ]; then bad "no coverage progress"
    else ok; fi
fi

if scenario magic-bytes; then
    seeds "$W/in-magic" AAAA
    fuzz magic 120 -X -i "$W/in-magic" -- "$W/magic"
    has_sig 11 && ok || bad "crash not found"
fi

if scenario hang; then
    seeds "$W/in-hang" a
    fuzz hang 20 -t 50 -i "$W/in-hang" -- "$W/hang"
    [ $RC -eq 0 ] && [ "$(hangs)" -ge 1 ] && ok || bad "hang not recorded (rc $RC)"
fi

if scenario signals; then
    seeds "$W/in-sig" x F I B A
    fuzz sig 2 -i "$W/in-sig" -- "$W/signals"
    if has_sig 08 && has_sig 04 && has_sig 07 && has_sig 06; then ok; else
        bad "missing signals: $(ls "$OUT/main/crashes" | tr '\n' ' ')"
    fi
fi

if scenario empty-seed; then
    mkdir -p "$W/in-empty"
    : >"$W/in-empty/empty"
    fuzz empty 3 -i "$W/in-empty" -- "$W/sw"
    if [ $RC -ne 0 ]; then bad "rn2 exit $RC with an empty seed"
    elif [ "$(queue)" -lt 2 ]; then bad "no progress from an empty seed"
    else
        seeds "$W/in-tiny" '' 1 12
        fuzz tiny 3 -D -i "$W/in-tiny" -- "$W/sw"
        [ $RC -eq 0 ] && ok || bad "rn2 -D exit $RC with 0-2 byte seeds"
    fi
fi

if scenario crash-exitcode; then
    seeds "$W/in-exit" x E
    fuzz exitcode 2 -e 77 -i "$W/in-exit" -- "$W/signals"
    has_sig_or exit_77 && ok || bad "exit code 77 not treated as crash"
fi

if scenario file-input; then
    seeds "$W/in-file" AA
    fuzz file 120 -X -i "$W/in-file" -- "$W/file" @@
    has_sig 06 && ok || bad "crash not found through @@"
fi

if scenario file-input-unlink; then
    seeds "$W/in-unl" a
    fuzz unl 60 -X -i "$W/in-unl" -- "$W/unlink" @@
    has_sig 06 && ok || bad "crash lost after the target deleted its input file"
fi

if scenario persistent-shm; then
    seeds "$W/in-pers" AAAA
    fuzz pers 120 -X -i "$W/in-pers" -- "$W/persist"
    if ! grep -q "persistent mode" "$LOG"; then bad "persistent mode not detected"
    elif ! grep -q "shared-memory test cases" "$LOG"; then bad "shm test cases not detected"
    elif ! has_sig 06; then bad "crash not found"
    else ok; fi
fi

if scenario persistent-stdin; then
    seeds "$W/in-pst" AAAA
    fuzz pst 120 -X -i "$W/in-pst" -- "$W/persist_stdin"
    has_sig 06 && ok || bad "crash not found"
fi

if scenario multi-fuzz && [ -x "$W/multi/prog" ]; then
    seeds "$W/in-multi" '[a]'
    fuzz multi 120 -X -i "$W/in-multi" -- "$W/multi/prog"
    has_sig 06 && ok || bad "crash not found"
fi

if scenario cxx-fuzz && [ -x "$W/cxx" ]; then
    seeds "$W/in-cxx" AAAA
    fuzz cxx 120 -X -i "$W/in-cxx" -- "$W/cxx"
    has_sig 06 && ok || bad "crash not found"
fi

if scenario scalar-kernels; then
    seeds "$W/in-sc" AAAA
    RN2_NO_AVX2=1 fuzz scalar 120 -X -i "$W/in-sc" -- "$W/magic"
    grep -q "scalar kernels" "$LOG" && has_sig 11 && ok || bad "scalar run failed"
fi

if scenario deterministic; then
    seeds "$W/in-det" AAAA
    fuzz det 120 -X -D -i "$W/in-det" -- "$W/magic"
    has_sig 11 && ok || bad "crash not found with -D"
fi

if scenario resume; then
    seeds "$W/in-res" AAAA
    fuzz res 3 -i "$W/in-res" -- "$W/sw"
    before=$(queue)
    LOG=$W/res2.log
    timeout 60 rn2 -q -V 2 -i - -o "$OUT" -- "$W/sw" >"$LOG" 2>&1
    rc=$?
    [ $rc -eq 0 ] && [ "$(queue)" -ge "$before" ] && grep -q resuming "$LOG" && ok ||
        bad "resume failed (rc $rc)"
fi

if scenario parallel; then
    seeds "$W/in-par" AAAA
    RN2_SYNC_MS=1000 fuzz par 6 -j 2 -i "$W/in-par" -- "$W/magic"
    if [ $RC -ne 0 ]; then bad "rn2 -j exit $RC"
    elif grep -q "exited unexpectedly" "$LOG"; then bad "a worker died"
    elif [ "$(INST=w00 queue)" -lt 1 ] || [ "$(INST=w01 queue)" -lt 1 ]; then bad "empty worker queue"
    elif [ ! -f "$OUT/w01/.synced/w00" ] || [ ! -f "$OUT/w00/.synced/w01" ]; then bad "no sync"
    else ok; fi
fi

if scenario parallel-exit-on-crash; then
    seeds "$W/in-pX" x
    started=$(date +%s)
    fuzz parX 100 -j 2 -X -i "$W/in-pX" -- "$W/signals"
    took=$(($(date +%s) - started))
    if [ $RC -ne 0 ]; then bad "rn2 -j -X exit $RC"
    elif [ $took -ge 90 ]; then bad "workers kept running after a crash (${took}s)"
    else ok; fi
fi

if scenario tmin; then
    printf 'RN2!AAAAAAAAAAAAAAAAAAAAAAAAAA' >"$W/tmin.in"
    LOG=$W/tmin.log
    rn2-tmin -q -i "$W/tmin.in" -o "$W/tmin.out" -- "$W/magic" >"$LOG" 2>&1
    [ "$(cat "$W/tmin.out" 2>/dev/null)" = "RN2!" ] && ok ||
        bad "minimised to '$(cat "$W/tmin.out" 2>/dev/null)'"
fi

if scenario cmin; then
    seeds "$W/cmin-in" aaaa bbbb Raaa Rbbb RNaa RN2a RN2b zz  # 5 distinct paths
    LOG=$W/cmin.log
    rn2-cmin -q -i "$W/cmin-in" -o "$W/cmin-out" -- "$W/magic" >"$LOG" 2>&1
    n=$(ls "$W/cmin-out" 2>/dev/null | wc -l)
    [ "$n" -eq 5 ] && ok || bad "kept $n files, expected 5"
fi

# ----------------------------------------------------------- binary mode --
for kind in dyn pie static; do
    case $kind in
    dyn) flags="-O2 -no-pie" ;;
    pie) flags="-O2 -fpie -pie" ;;
    static) flags="-O2 -static" ;;
    esac
    for t in magic signals switch hang; do
        gcc $flags "$SRC/$t.c" -o "$W/b-$t-$kind" 2>"$W/b-build.log" || true
    done

    if scenario "binary-$kind-magic"; then
        if [ -x "$W/b-magic-$kind" ]; then
            seeds "$W/in-bm" AAAA
            fuzz "bm-$kind" 180 -B -X -i "$W/in-bm" -- "$W/b-magic-$kind"
            has_sig 11 && ok || bad "crash not found"
        else
            skipped "cannot build $kind binary"
        fi
    fi
    if scenario "binary-$kind-nofalse"; then
        if [ -x "$W/b-switch-$kind" ]; then
            seeds "$W/in-bs" 3 7
            fuzz "bs-$kind" 5 -B -i "$W/in-bs" -- "$W/b-switch-$kind"
            if [ $RC -ne 0 ]; then bad "rn2 exit $RC"
            elif [ "$(crashes)" -ne 0 ]; then bad "false crash: $(ls "$OUT/main/crashes")"
            else ok; fi
        else
            skipped "cannot build $kind binary"
        fi
    fi
    if scenario "binary-$kind-signals"; then
        if [ -x "$W/b-signals-$kind" ]; then
            seeds "$W/in-bsig" x F I B A
            fuzz "bsig-$kind" 2 -B -i "$W/in-bsig" -- "$W/b-signals-$kind"
            if has_sig 08 && has_sig 04 && has_sig 07 && has_sig 06; then ok; else
                bad "missing signals: $(ls "$OUT/main/crashes" 2>/dev/null | tr '\n' ' ')"
            fi
        else
            skipped "cannot build $kind binary"
        fi
    fi
done

gcc -O1 "$SRC/int3.c" -o "$W/b-int3" 2>>"$W/b-build.log" || true
gcc -O0 -pthread "$SRC/threads.c" -o "$W/b-threads" 2>>"$W/b-build.log" || true
gcc -O1 "$SRC/slow.c" -o "$W/b-slow" 2>>"$W/b-build.log" || true

if scenario binary-own-int3 && [ -x "$W/b-int3" ]; then
    printf T >"$W/int3.in"
    LOG=$W/int3.log
    timeout 60 rn2-showmap -B -t 2000 -i "$W/int3.in" -o "$W/int3.map" -- "$W/b-int3" >"$LOG" 2>&1
    grep -q CRASH "$LOG" && ok || bad "the target's own int3 was not reported as a crash"
fi

if scenario binary-threads && [ -x "$W/b-threads" ]; then
    printf x >"$W/thr.in"
    LOG=$W/threads.log
    : >"$LOG"
    n=0
    for i in $(seq 30); do
        rn2-showmap -B -i "$W/thr.in" -o "$W/thr.map" -- "$W/b-threads" >>"$LOG" 2>&1 || n=$((n + 1))
    done
    [ $n -eq 0 ] && ok || bad "$n/30 runs reported a crash"
fi

if scenario binary-slow-input && [ -x "$W/b-slow" ]; then
    seeds "$W/in-slow" a
    fuzz slow 15 -B -t 30 -i "$W/in-slow" -- "$W/b-slow"
    got=0
    for q in "$OUT"/main/queue/id_*; do
        [ "$(head -c 1 "$q")" = S ] && got=1
    done
    [ $RC -eq 0 ] && [ $got = 1 ] && ok || bad "slow input with new blocks was dropped (rc $RC)"
fi

if scenario binary-malformed-elf && [ -x "$W/b-switch-dyn" ]; then
    LOG=$W/badelf.log
    : >"$LOG"
    good=1
    printf a >"$W/badelf.in"
    cp "$W/b-switch-dyn" "$W/bad-phoff"
    printf '\x00\xff\xff\xff\xff\xff\xff\xff' | dd of="$W/bad-phoff" bs=1 seek=32 conv=notrunc 2>/dev/null
    rn2-showmap -B -q -i "$W/badelf.in" -o "$W/badelf.map" -- "$W/bad-phoff" >>"$LOG" 2>&1
    [ $? -ge 128 ] && good=0
    grep -q "truncated program header" "$LOG" || good=0
    if command -v python3 >/dev/null; then
        cp "$W/b-switch-dyn" "$W/bad-shname"
        python3 - "$W/bad-shname" <<'PY'
import struct, sys
d = bytearray(open(sys.argv[1], 'rb').read())
shoff, = struct.unpack_from('<Q', d, 0x28)
shnum, = struct.unpack_from('<H', d, 0x3c)
for i in range(shnum):  # every PROGBITS section name points far outside
    o = shoff + i * 64
    if struct.unpack_from('<I', d, o + 4)[0] == 1:
        struct.pack_into('<I', d, o, 0x7ffffff0)
phoff, = struct.unpack_from('<Q', d, 0x20)
phnum, = struct.unpack_from('<H', d, 0x38)
for i in range(phnum):  # hide PT_GNU_EH_FRAME: take the section path
    o = phoff + i * 56
    if struct.unpack_from('<I', d, o)[0] == 0x6474e550:
        struct.pack_into('<I', d, o, 0x6474e650)
open(sys.argv[1], 'wb').write(d)
PY
        rn2-showmap -B -q -i "$W/badelf.in" -o "$W/badelf.map" -- "$W/bad-shname" >>"$LOG" 2>&1
        [ $? -ge 128 ] && good=0
    fi
    [ $good = 1 ] && ok || bad "rn2 crashed on a malformed ELF"
fi

if scenario binary-hang && [ -x "$W/b-hang-dyn" ]; then
    seeds "$W/in-bh" a
    fuzz bh 20 -B -t 50 -i "$W/in-bh" -- "$W/b-hang-dyn"
    [ $RC -eq 0 ] && [ "$(hangs)" -ge 1 ] && ok || bad "hang not recorded"
fi

if scenario binary-refuses-instrumented; then
    LOG=$W/refuse.log
    seeds "$W/in-ref" a
    rn2 -q -B -V 1 -i "$W/in-ref" -o "$W/ref" -- "$W/sw" >"$LOG" 2>&1
    grep -q "built with rn2-cc" "$LOG" && ok || bad "rn2 -B accepted an rn2-cc binary"
fi

if scenario uninstrumented-refused; then
    LOG=$W/uninst.log
    seeds "$W/in-un" a
    rn2 -q -V 1 -i "$W/in-un" -o "$W/un" -- "$W/b-switch-dyn" >"$LOG" 2>&1
    grep -q "not instrumented" "$LOG" && ok || bad "plain binary accepted in source mode"
fi

if scenario bad-target-messages; then
    LOG=$W/badtgt.log
    seeds "$W/in-bt" a
    d=$W/bt
    mkdir -p "$d"
    cp "$W/b-switch-dyn" "$d/noexec" && chmod -x "$d/noexec"
    printf 'MZ\x90\x00' >"$d/app.exe" && chmod +x "$d/app.exe"
    printf 'MZ\x90\x00' >"$d/app2.exe"
    head -c 64 /dev/urandom | tr -d 'MZ#\177' >"$d/random.bin"
    msg() { rn2 -q -B -V 1 -i "$W/in-bt" -o "$d/out" -- "$@" 2>&1 | tr -d '\r'; }
    : >"$LOG"
    check() { # check <expected text> <target>
        local m
        m=$(msg "$2")
        echo "$2: $m" >>"$LOG"
        [[ $m == *"$1"* ]]
    }
    if check "does not exist" "$d/missing" && check "not found in PATH" rn2-no-such-tool &&
        check "is a directory" "$d" && check "chmod +x" "$d/noexec" &&
        check "Windows program" "$d/app.exe" && check "Windows program" "$d/app2.exe" &&
        check "not a program" "$d/random.bin"; then ok; else bad "unclear target error"; fi
fi

echo
echo "  $pass passed, $fail failed, $skip skipped"
if [ $fail -ne 0 ]; then
    printf '  failed: %s\n' "${failed[*]}"
    exit 1
fi
