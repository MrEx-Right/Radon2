#!/usr/bin/env bash
# Radon 2 vs AFL++ across CPU core layouts: runs bench/hybrid.sh once per
# layout, one after another, and keeps one campaign JSON with every run.
#
#   bench/cores.sh [seconds-per-run] [campaign-json]
#
# Before the first run it measures every vCPU alone, twice, and a few pairs at
# once with a throughput-bound integer loop. Under WSL2 the host schedules the
# vCPU threads on whichever P or E core it likes, so the same vCPU can score
# very differently between rounds: the probe records that drift.
# PROBE_ONLY=1 stops after that; REPROBE=1 measures again.
#
# Layouts (override with RUNS, one "id|label|LANES|SAMPLER_CPU|GCOV_CPU" per line):
#   x1  1 vCPU per lane, both targets (4 busy vCPUs)
#   x2  2 vCPUs per lane (-M/-S), both targets (8 busy vCPUs)
#   x4  libpng only, 4 vCPUs per fuzzer (8 busy vCPUs)
set -euo pipefail

DUR=${1:-1800}
B=$(cd "$(dirname "$0")" && pwd)
OUT=${2:-$B/results/cores/data.json}
CW=${CW:-$B/cores-work}
mkdir -p "$CW" "$(dirname "$OUT")"

RUNS=${RUNS:-"x1|1 vCPU per lane|rn2:cjson:0 afl:cjson:2 afl:png:4 rn2:png:6|8|10
x2|2 vCPUs per lane (-M/-S)|rn2:cjson:0,1 afl:cjson:2,3 afl:png:4,5 rn2:png:6,7|8|10
x4|libpng, 4 vCPUs per fuzzer (-M/-S)|rn2:png:0,1,2,3 afl:png:4,5,6,7|8|10"}

# ---------------------------------------------------------------- probe --
probe() {
    local src=$CW/spin.c bin=$CW/spin c p a b ra rb solo="" pairs=""
    cat >"$src" <<'EOF'
#include <stdint.h>
#include <stdio.h>
#include <time.h>
int main(void) {
    struct timespec a, b;
    volatile uint64_t sink = 0;
    uint64_t s[8] = {1, 2, 3, 4, 5, 6, 7, 8}, n = 0;
    clock_gettime(CLOCK_MONOTONIC, &a);
    do { /* 8 independent chains: limited by core width, hurt by SMT */
        for (int i = 0; i < 100000; i++)
            for (int k = 0; k < 8; k++) {
                uint64_t x = s[k];
                x ^= x << 13; x ^= x >> 7; x ^= x << 17;
                s[k] = x * 0x9E3779B97F4A7C15ull + k;
            }
        sink += s[0] ^ s[7];
        n += 100000;
        clock_gettime(CLOCK_MONOTONIC, &b);
    } while ((b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec) < 1.5e9);
    printf("%.1f\n", n / ((b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6) / 1e3);
    return 0;
}
EOF
    gcc -O2 -fno-tree-vectorize -o "$bin" "$src"
    local solo2=""
    for c in $(seq 0 $(($(nproc) - 1))); do
        solo+="${solo:+,}$(taskset -c "$c" "$bin")"
    done
    for c in $(seq 0 $(($(nproc) - 1))); do
        solo2+="${solo2:+,}$(taskset -c "$c" "$bin")"
    done
    for p in 0:1 2:3 4:5 0:2 8:9 8:10; do
        a=${p%:*} b=${p#*:}
        ra=$(mktemp) rb=$(mktemp)
        taskset -c "$a" "$bin" >"$ra" &
        taskset -c "$b" "$bin" >"$rb" &
        wait
        pairs+="${pairs:+,}{\"a\":$a,\"b\":$b,\"ra\":$(cat "$ra"),\"rb\":$(cat "$rb")}"
        rm -f "$ra" "$rb"
    done
    echo "{\"unit\":\"M steps/s\",\"solo\":[$solo],\"solo2\":[$solo2],\"pairs\":[$pairs]}" >"$CW/probe.json"
}

# ---------------------------------------------------------------- merge --
# Writes the campaign JSON from the probe, the run plan and each run's live.json.
merge() {
    python3 -I - "$CW" "$OUT" "$DUR" <<'EOF'
import json, os, sys, time
cw, out, dur = sys.argv[1], sys.argv[2], int(sys.argv[3])
def load(p):
    try:
        return json.load(open(p))
    except (OSError, ValueError):
        return None
plan = load(os.path.join(cw, "plan.json")) or []
runs = []
for r in plan:
    d = load(os.path.join(cw, r["id"], "live.json"))
    st = "done" if d and d.get("status") == "done" else ("running" if d else
         ("building" if os.path.isdir(os.path.join(cw, r["id"])) else "queued"))
    runs.append(dict(r, status=st, data=d))
doc = {"updated": int(time.time()), "dur": dur, "probe": load(os.path.join(cw, "probe.json")),
       "finished": os.path.exists(os.path.join(cw, "campaign-done")), "runs": runs}
tmp = out + ".tmp"
with open(tmp, "w") as fh:
    json.dump(doc, fh, separators=(",", ":"))
os.replace(tmp, out)
EOF
}

rm -f "$CW/campaign-done"
plan=""
while IFS='|' read -r id label lanes scpu gcpu; do
    [ -n "$id" ] || continue
    rm -rf "${CW:?}/$id"
    plan+="${plan:+,}{\"id\":\"$id\",\"label\":\"$label\",\"lanes\":\"$lanes\",\"sampler_cpu\":$scpu,\"gcov_cpu\":$gcpu}"
done <<<"$RUNS"
echo "[$plan]" >"$CW/plan.json"

if [ ! -f "$CW/probe.json" ] || [ -n "${REPROBE:-}" ]; then
    echo "[*] probing CPUs"
    probe
fi
merge
[ -z "${PROBE_ONLY:-}" ] || exit 0

(while :; do merge; sleep 20; done) &
MPID=$!
trap 'kill $MPID 2>/dev/null || true' EXIT

while IFS='|' read -r id label lanes scpu gcpu; do
    [ -n "$id" ] || continue
    echo "[*] run $id: $label ($lanes)"
    mkdir -p "$CW/$id"
    WORK=$CW/$id LANES=$lanes SAMPLER_CPU=$scpu GCOV_CPU=$gcpu LABEL=$label \
        bash "$B/hybrid.sh" "$DUR" "$CW/$id/live.json" >"$CW/$id.log" 2>&1 ||
        echo "[-] run $id failed, see $CW/$id.log"
    merge
done <<<"$RUNS"
touch "$CW/campaign-done"
kill $MPID 2>/dev/null || true
merge
echo "[+] campaign done: $OUT"
