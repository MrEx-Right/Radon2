# Radon 2 vs AFL++, short crash hunt on crashlab2, 2026-12-19

- Target: crashlab2 (`~/crashlab2` in WSL), 20 planted bugs, no easy ones: 10 medium memory
  (B01–B10), 5 hard memory (B11–B15), 5 medium loops (B16–B20). `./run.sh verify` before the
  run: all 20 PoCs gave the expected crash/hang and the right `@@BUG` marker on all three
  builds, seeds clean.
- rn2 `2.0.2-dev` (working tree on top of `0b4f2d3`) via rn2-cc (gcc 13.3) + ASan; AFL++ 4.09c
  via afl-clang-fast (clang 18.1.3) + ASan; both `-O1 -g -fno-omit-frame-pointer`, default
  settings (no CmpLog, no dictionary), same seeds.
- 3 runs per fuzzer, all 6 at once: rn2 cpu0/2/4, AFL++ cpu1/3/5, sampler cpu8, triage cpu10.
  Placement checked with `ps -eLo psr` after start.
- Short run on request: aimed at a fixed 30 min (not the "until flat" rule). The stop step ran
  inside a 30-min monitor that expired at 29:50, so the six runs were stopped together by
  `pkill -INT` at **36:42** (2202 s wall). Numbers are given at 30 min and at the stop.
- Triage: 0 files failed to map, in every run.

## Score

| | run 1 | run 2 | run 3 | union | medium memory (10) | hard memory (5) | loops (5) |
|---|---:|---:|---:|---:|---:|---:|---:|
| rn2 | 17 | 18 | 18 | **19** | 10/10/10 | 3/3/3 | 4/5/5 |
| AFL++ | 14 | 16 | 16 | 18 | 8/8/8 | 1/3/3 | 5/5/5 |

At 30 min: rn2 16/18/18 (union 19), AFL++ 14/16/16 (union 18). The only change after minute
30 was B08 in rn2 #1 at 35:21.

- Only rn2 found: **B01** (all three runs) and **B08** (all three runs). No AFL++ run found
  either.
- Only AFL++ found: **B14** (CA FE VM pop underflow), in one run at 2:30. On 2026-12-17 it was
  the other way round (B14 only in one rn2 run).
- rn2 #1 missed the loop B16; every other run found all five loops.

Previous crashlab2 (2026-12-17, rn2 2.0.1-dev, at 30 min): rn2 18/19/19 (union 20),
AFL++ 14/15/16 (union 18). Today: rn2 one or two bugs lower per run and B14 missing from its
union, AFL++ about the same. With three runs per side, that is within run-to-run spread.

## Time to first find (m:ss)

| bug | tier | rn2 #1 | rn2 #2 | rn2 #3 | AFL++ #1 | AFL++ #2 | AFL++ #3 |
|---|---|---:|---:|---:|---:|---:|---:|
| B01 stack overflow | medium | 4:43 | 26:18 | 8:13 | – | – | – |
| B02 heap overflow | medium | 0:17 | 1:01 | 2:00 | 0:01 | 0:02 | 0:24 |
| B03 heap OOB read | medium | 0:24 | 0:01 | 0:01 | 0:01 | 0:01 | 0:12 |
| B04 heap overflow | medium | 0:06 | 0:13 | 0:15 | 0:19 | 15:48 | 0:03 |
| B05 use-after-free read | medium | 0:00 | 0:00 | 0:00 | 0:25 | 0:18 | 0:00 |
| B06 double free | medium | 0:01 | 0:00 | 0:00 | 0:41 | 0:17 | 0:00 |
| B07 bad free | medium | 0:01 | 0:00 | 0:00 | 0:11 | 0:00 | 0:00 |
| B08 VM stack overflow | medium | 35:21 | 5:33 | 3:32 | – | – | – |
| B09 VM local index overflow | medium | 0:00 | 0:57 | 0:49 | 0:01 | 0:00 | 0:37 |
| B10 VM call recursion | medium | 0:06 | 0:57 | 0:49 | 0:02 | 0:00 | 0:40 |
| B11 "LZ" back-reference | hard | 21:54 | 13:51 | 9:25 | – | 16:40 | 7:09 |
| B12 "CN" counter overflow | hard | – | 5:43 | – | – | – | 18:37 |
| B13 v4 + 0x21 signed offset | hard | 6:45 | – | 8:34 | – | 27:50 | – |
| B14 CA FE VM pop underflow | hard | – | – | – | – | 2:30 | – |
| B15 "HX" odd hex digit | hard | 5:36 | 6:49 | 8:53 | 3:40 | – | 13:51 |
| B16 loop | medium | – | 0:16 | 0:12 | 0:23 | 0:31 | 0:30 |
| B17 loop | medium | 0:04 | 0:18 | 0:04 | 0:07 | 0:09 | 0:06 |
| B18 loop | medium | 8:53 | 6:55 | 2:54 | 3:05 | 2:21 | 10:28 |
| B19 loop | medium | 0:01 | 1:00 | 0:49 | 0:01 | 0:01 | 0:38 |
| B20 loop | medium | 0:33 | 0:28 | 1:09 | 1:36 | 0:28 | 0:19 |

## Speed, timeouts, saved files

| run | exec/s | execs | total_tmouts | exec_timeout | saved crashes | saved hangs |
|---|---:|---:|---:|---:|---:|---:|
| rn2 #1 | 528 | 1.23 M | 33,721 | 20 ms | 110 | 91 |
| rn2 #2 | 732 | 1.70 M | 15,072 | 20 ms | 116 | 89 |
| rn2 #3 | 810 | 1.88 M | 8,488 | 20 ms | 116 | 79 |
| AFL++ #1 | 1,046 | 2.30 M | – | 20 ms | 77 | 57 |
| AFL++ #2 | 1,130 | 2.49 M | – | 20 ms | 78 | 50 |
| AFL++ #3 | 1,042 | 2.29 M | – | 20 ms | 79 | 63 |

- AFL++ ran 1.2–1.9x more executions per pair, more than on 2026-12-17 (1.1–1.5x); rn2 still
  found more bugs per run. rn2's exec/s reads ~5 % low because of the clock skew below.
- rn2 #1 spent about 674 s in timeouts (33,721 × 20 ms), ~29 % of its run, which explains its
  low rate. AFL++ 4.09c leaves `total_tmouts` empty, so there is no AFL++ figure.

## Clocks

`CLOCK_MONOTONIC` ran 5.4 % fast against wall time (measured before the hybrid run the same
evening). rn2's `run_time` reads 2322 s against AFL++'s 2202 s for the same wall-clock run
(+5.4 %). Both were stopped at the same moment, far below `-V 7920`.

## Caveats

- Three runs per fuzzer; aimed at 30 min, ran 36:42.
- Planted bugs; AFL++ without CmpLog or a dictionary.
- Different instrumenting compilers (gcc 13 vs clang 18).
