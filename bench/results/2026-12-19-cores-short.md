# rn2 vs AFL++, short hybrid run (x1 only), 2026-12-19

Short run on request: only the x1 layout, planned for a fixed 30 min and
stopped by hand at **26 min 4 s** (1564 s wall clock) when the user asked to
move on. Not the usual "run until flat" rule, so treat it as a smoke check.

- rn2 2.0.2-dev (working tree on top of `0b4f2d3`, uncommitted fixes), AFL++ 4.09c,
  afl-clang-fast (clang 18.1.3), rn2-cc (gcc 13.3.0). i5-12450H, WSL2 5.15.153.1, 12 vCPUs.
- Layout: rn2 cJSON cpu0, AFL++ cJSON cpu2, AFL++ libpng cpu4, rn2 libpng cpu6;
  sampler cpu8, gcov replay cpu10. Every lane vCPU at 98.7–98.8 % for the whole run,
  the others idle (≤ 0.7 %).
- Coverage is neutral: every lane's queue replayed through `gcc --coverage -O0`.
- Build and tests before the run: `make -j8` clean, `make test` 59 passed, 0 failed.

## Line coverage (rn2 / AFL++)

| target | at 15 min | at 25 min | at stop (26 min) |
|---|---|---|---|
| cJSON (of 1383) | 677 / **682** | 685 / 685 | 685 / **686** |
| libpng (of 19083) | 2968 / **2984** | 2970 / **2984** | **3000** / 2984 |

Branches at stop: cJSON 440 / 444, libpng 765 / 756. No crashes; hangs saved:
libpng rn2 1, AFL++ 2. rn2 libpng jumped from 2970 to 3000 in its last minute
(the final replay after the stop).

Previous x1 (2026-12-17, at 30 min): cJSON 681 / 669, libpng 3016 / 3002, so rn2
was ahead on both then. This run: a tie on cJSON, rn2 ahead on libpng only at the
very end. One run each, so the difference is within run-to-run noise.

## Speed (exec/s, average over the run)

| target | rn2 | AFL++ | ratio |
|---|---|---|---|
| cJSON | 3,230 | 5,854 | 0.55x |
| libpng | 4,242 | 5,117 | 0.83x |

2026-12-17 x1: 0.83x (cJSON), 0.86x (libpng). libpng is unchanged; cJSON is worse.
rn2's cJSON rate fell steadily over the run (5.0k at 2 min, 3.6k at 13 min,
`execs_per_sec_now` 2.4k at 15 min) while AFL++ stayed near 6k.

## Why rn2 is slow on cJSON: queue inputs are large

Queue file sizes for cJSON at ~15 min: rn2 avg **3.2 KB** (max 92 KB), AFL++ avg
**207 B** (max 30 KB). cJSON parses the whole input on every exec, so the bigger
queue costs exec/s. This is not new with today's changes: rn2 queues were already
3–5x larger than AFL++'s on 2026-12-10 (cJSON avg 3.2 KB vs 0.46 KB) and on
2026-12-17 x2 (cJSON 2.2 KB vs 0.7–0.9 KB, libpng 2.7–3.4 KB vs 0.4–0.7 KB).
Today's diff touches binary mode (traps, dry-run order) and one-off start-up code
(fd setup, shm id parsing, the cpuid check); nothing on the source-mode per-exec path.
rn2 does trim (16 → 1024 steps) and favours by `exec_us × len` like AFL++, so the
growth comes from somewhere else. Worth a look before the v2.1.0 speed work.

## Clocks

`CLOCK_MONOTONIC` ran 5.4 % fast against `CLOCK_REALTIME` over a 60 s sleep
(60.001 s vs 56.934 s). Not an rn2 bug: `-V` was set to 7920 s and both fuzzers
were stopped at the same wall-clock moment with `pkill -INT`.

## CPU probe

Solo speed per vCPU, two rounds, 162.6–185.6 M steps/s; the largest round-to-round
change was cpu0 (162.6 → 182.2, 11 %). Pairs on sibling vCPUs ran at 137–149 each.

Data: `bench/results/cores/data.json`.
