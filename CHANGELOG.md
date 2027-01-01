# Changelog

All notable changes to **Radon** are documented here. Radon 2 follows
[Semantic Versioning](https://semver.org).

## [2.1.1] - 2027-01-02
### Fixed
- **Comparison logging:** checks between two fields of the input (`a == b`,
  `memcmp(tag1, tag2, n)`) are solved. The value written into the entry came
  from the colorized run, where the other field held random bytes, so the two
  sides still differed.
- **Crashes saved as hangs, or not at all:** where core dumps are piped to a
  program (apport, systemd-coredump), the kernel ignores a core limit of 0, so
  every crash waited for that program and ran into the timeout. Targets now
  get a limit of 1, which turns the dumps off.
- **Binary mode, lost crashes:** every `abort()` / `assert()`, every `-e` exit
  code and every call through NULL counted as one bug, and all but the first
  were dropped. Crashes without an address in the program's own code are now
  run once more in a second fork server that keeps all its traps, and told
  apart by the blocks they reach.
- **Binary mode, lost hangs:** once one hang was saved, a loop in code that
  normal inputs run as well was never saved. Hangs are told apart by the same
  full trace, taken only when the place it hangs in is new. A run that is
  merely slow no longer hides an endless loop in the same place.
- **Binary mode, duplicate crashes:** a crash in a PIE was saved again after
  every fork server restart, because its address moved with ASLR.

### Added
- `fuzzer_stats`: `trace_execs`, the runs in that second fork server.

## [2.1.0] - 2026-12-31
### Added
- **Comparison logging.** `RN2_CMPLOG=1 rn2-cc` makes a second build of the
  target that records the operands of its comparisons, and `rn2 -c <build>`
  uses it: every new queue entry is run there once, operands that come from
  the input are located, and the value the target expects is written in their
  place. It covers 1- to 8-byte integers in both byte orders, `switch`,
  `memcmp`, `bcmp`, `str(n)cmp`, `str(n)casecmp`, `strstr`, `memmem` and
  numbers parsed from text, in executables and shared libraries, with gcc and
  clang, with and without ASan. Source mode only.
- `fuzzer_stats`: `cmplog_execs`, `i2s_execs`, `i2s_finds`, `auto_tokens`.

### Changed
- Havoc copies, inserts and deletes small blocks in the first queue cycle and
  larger ones later, inserts long constant runs rarely, and deletes as often
  as it inserts: queue entries stay short and the target fast.
- An entry whose mutants keep timing out gets less energy, and a pass over it
  ends early when most of its time goes to waiting.

## [2.0.3] - 2026-12-20
### Fixed

**Binary mode (`-B`)**
- Dynamic targets whose libraries call `setenv()` or `unsetenv()` in a
  constructor start again: the runtime reads `AT_ENTRY` from
  `/proc/self/auxv` instead of walking past libc's `environ`, which had
  moved to the heap or shrunk (the target died of `SIGSEGV` at start-up).
- An input that crashes or hangs no longer uses up the one-shot traps of
  the blocks it reached: they stay armed for the first input that gets
  there and finishes, which is then queued. Before, such blocks were lost
  to the queue for the rest of the campaign.
- Seeds are calibrated shortest first, so a small seed is credited with
  (and favored for) the blocks it shares with a bigger one.
- A `SIGTRAP` the trap handler does not own (single step, `kill`) is no
  longer read at `rip - 1` first: on an unmapped page that faulted and the
  crash was saved as `SIGSEGV`.
- A function symbol or FDE that starts inside an instruction of another,
  cleanly decoded function gets no trap (it corrupted that instruction).
- The decoder rejects VEX/EVEX behind `66`/`F2`/`F3`/`F0`/REX prefixes
  (`#UD` on hardware), so such data in `.text` is not taken for code.
- The fork server keeps a private, read-only copy of the block table, and a
  fork server restart rewrites the shared one: a target that scribbles on
  the shared table can no longer make the server write to wild addresses
  or end the campaign.

**Engine and tools**
- `rn2-showmap`, `rn2-tmin` and `rn2-cmin` started with stdin closed
  (`0<&-`) gave the target no stdin: the input landed on fd 0 with
  close-on-exec set. All four programs now put `/dev/null` on any closed
  standard descriptor before opening anything.
- The fork server pipes and the input are moved out of the way before they
  are placed on fds 198/199/0, so inherited descriptors in that range no
  longer break the hand-over.
- The FAST schedule's path counters saturate instead of wrapping, and
  `rn2_next_pow2()` no longer shifts by 32 (undefined behaviour) above 2^31:
  the most fuzzed paths of a long campaign got the most energy.
- `rn2-cmin` keeps empty inputs (they can reach their own branches).
- The `-j` view no longer shows ~213503982334 days when a worker stamps a
  find just after the frame's clock was read.
- The AVX2 check makes sure CPUID leaf 7 exists before reading it.
- An empty or non-numeric shared memory id in the environment is treated as
  absent instead of attaching segment 0.

## [2.0.2] - 2026-12-17
### Fixed

**Binary mode (`-B`)**
- Static ELFs whose executable `PT_LOAD` segments are not adjacent (custom
  linker scripts) no longer stop the runtime at start: each segment is made
  writable on its own instead of one range over the gap.

**Engine**
- Sync imports empty inputs from other instances.
- On resume, the crash and hang counts are the number of saved files, not
  the highest id + 1.
- `rn2_could_be_interest` (`-D`) no longer shifts into the sign bit of an
  `int` (undefined behaviour reported by UBSan).

**Toolchain and runtime**
- `rn2-cc -static-pie` programs no longer crash at start (`--dynamic-list`
  was added as for dynamic programs).
- `rn2-cc` finds `-r` in `-Wl,` lists of any length; past 255 bytes it was
  missed and the runtime ended up linked twice.
- `rn2-as` puts its temporary file in `TMPDIR`, rejects an invalid
  `RN2_INST_RATIO` instead of silently instrumenting nothing, and frees its
  argument list (LeakSanitizer builds failed every compile).
- `rn2-showmap`, `rn2-tmin` and `rn2-cmin` free the target's argv and block
  table on exit.

## [2.0.1] - 2026-12-13
### Fixed

**Binary mode (`-B`)**
- Signals the target sends itself (`raise(SIGSEGV)`, `raise(SIGBUS)`,
  `kill`) are reported as crashes instead of being swallowed.
- Threads that hit the same fresh breakpoint at once no longer produce a false
  `SIGTRAP` crash.
- A block that starts with the target's own `int3` is no longer trapped: the
  target dies of its `SIGTRAP` instead of looping until the timeout.
- A slow input that reaches new blocks is queued instead of dropped, so those
  blocks are not lost for the rest of the campaign.
- A malformed ELF (overflowing header offsets, bad section names, broken
  `.eh_frame` records) is rejected instead of crashing `rn2`.
- The decoder gets AMD SSE4a `extrq`/`insertq` right and rejects EVEX map 0.

**Engine**
- An empty seed no longer makes `rn2` spin forever at 100% CPU (and ignore
  `-V`); empty and 1–3 byte inputs are fuzzed normally, also with `-D`.
- A fork server that keeps dying stops the run with a clear error instead of
  being restarted forever.
- `@@`: a target that deletes, renames or appends to its input file no longer
  makes later runs read stale or missing data.
- `-j N -X` stops every worker once one finds a crash.
- Sync no longer skips peer inputs forever when a session stops mid-import.

**Toolchain and runtime**
- `rn2-cc -x c -` links (`rn2-rt.o` was being compiled as C), and sources read
  from stdin or built with `-flto` are instrumented.
- Shared libraries link with `-Wl,-z,defs`, load in programs built without
  `rn2-cc`, and report coverage when `dlopen`ed by an instrumented program.
- `rn2-cc` no longer adds the runtime to `ld -r` links and knows more options
  that take a value (`-target`, `-isysroot`, `-Xclang`...).
- `rn2-as` really stops when it would run itself (rn2's libdir on `PATH`).
- `<rn2.h>`: `RN2_FUZZ_BUF` and `RN2_FUZZ_LEN` work in any order and any
  number of times per iteration. `RN2_LOOP` / `RN2_INIT` build cleanly with
  `-Wpedantic`, with clang's `-Wall -Werror`, and (without `rn2-cc`) with
  `-O2 -D_FORTIFY_SOURCE`.
- The runtime finds its environment under musl, retries interrupted system
  calls in the fork server, and no longer leaks a `/dev/null` descriptor into
  the target.
- Tools use a unique temporary file, `rn2-showmap` skips subdirectories, `-e`
  is checked to be 1–255 everywhere, and `rn2-tmin` names the exit code it
  keeps.

### Changed
- The automatic timeout is 5× the average seed (2–3× for slow targets), at
  least the slowest seed, rounded up to 20 ms, instead of 5× the slowest
  seed. One slow seed no longer stretches every timeout: on a loop-heavy
  target this is 7–13% more executions per second.

## [2.0.0] - 2026-12-10
### ☢️ Radon 2: rewritten in C and x86-64 assembly

Radon 2 is a complete rewrite. No v1 code or file format carries over; the
command line is now `rn2`.

**Removed**
- The Go orchestrator, the Go IPC layer and `go.mod`. There is no Go left in
  the project.
- `radon`, `radon-cc`, `build.sh` and the per-run `fork` + `execv` executor.

**New architecture**
- `rn2`: the fuzzer, in C with AVX2 assembly kernels for the coverage map
  (scalar fallback chosen at run time, `RN2_NO_AVX2` to force it) and an
  xoshiro256** RNG in assembly.
- A real fork server inside the target, started from a libc-free runtime
  (raw syscalls + assembly). Persistent mode (`RN2_LOOP`), deferred start
  (`RN2_INIT`) and shared-memory test cases (`RN2_FUZZ_INIT`) through
  `<rn2.h>`. Test cases arrive on stdin through a memfd, or as a file with `@@`.
- `rn2-cc` / `rn2-c++`: drop-in compiler wrappers that run the real compiler
  and rewrite its assembly with `rn2-as`. All compiler flags, multi-file
  builds, C++ and clang (`RN2_CC=clang`) are supported. `rn2-as` instruments
  only real code (never jump tables or data), skips inline asm, keeps the red
  zone and flags intact and keeps its edge state in TLS, so threaded targets
  and shared objects are safe.
- Binary mode (`rn2 -B`) for uninstrumented ELF programs: its own x86-64
  decoder (legacy, VEX, EVEX, XOP) checked against `objdump` on more than
  1.5 million real instructions, basic block recovery from `.eh_frame` and
  symbols (stripped binaries work), one-shot `int3` coverage that is also
  removed in the fork server once hit, and injection through `LD_PRELOAD`
  (dynamic) or ptrace (static). PIE and non-PIE supported.
- Engine: calibration, favored-set culling, `fast`/`explore` schedules,
  trimming, deterministic stages (`-D`), havoc with size-changing mutations,
  splicing, dictionaries (`-x`), resume (`-i -`), crash and hang
  de-duplication.
- Crash detection: every fatal signal is classified (`SIGSEGV`, `SIGABRT`,
  `SIGFPE`, `SIGILL`, `SIGBUS`, ...), any exit code can count as a crash
  (`-e`), and sanitizer defaults (`ASAN_OPTIONS=abort_on_error=1:...`) are set
  when the user has not set them, so ASan builds work out of the box.
- CPU pinning: every instance binds itself and its target to a core no other
  `rn2` holds (`RN2_NO_AFFINITY` turns it off); on WSL2 this alone makes
  persistent targets about 4x faster.
- Parallel fuzzing: `-j N` pinned workers with a combined view, or `-M`/`-S`
  instances syncing through a shared output directory.
- A diff-drawn terminal UI, or one status line every 5 s with `-q`.
  `fuzzer_stats` and `plot_data` use AFL-compatible field names.
- Tools: `rn2-showmap`, `rn2-tmin`, `rn2-cmin`.
- `make test`: unit tests (including an `objdump` agreement check of the
  decoder) and end-to-end scenarios; GitHub Actions CI with gcc and clang.

**Benchmarks against AFL++ 4.09c** (README, *Benchmarks vs AFL++*)
- `bench/hybrid.sh`: rn2 and AFL++ run at the same time, each lane pinned to
  its own physical core; coverage is measured neutrally by replaying every
  queue through a `gcc --coverage` build, live during the run.
- `bench/bugfarm/`: a target with 20 planted bugs (15 memory errors under
  ASan, 5 infinite loops) and a triage build that maps every saved crash or
  hang to the bug it hit.
- `bench/plot.py` draws the README charts from the raw results in
  `bench/results/`.
- Results, 30 minutes each: line coverage within 1% of AFL++ (ahead on
  libpng, behind on cJSON); 14 and 15 bugs found per rn2 run against 12 and
  13 for AFL++ (15 vs 16 across both runs). AFL++ executes 1.3-1.8x faster.

**Fixed (v1 defects that motivated the rewrite)**
- Instrumenting jump-table labels in `.rodata` crashed harmless `switch`
  statements.
- Compiler flags (`-O2`, `-I`, `-l`, ...) were dropped and only single-file
  programs could be built.
- A hanging target hung the fuzzer: there was no timeout.
- Only `SIGSEGV`/`SIGABRT` exit codes counted as crashes.

## [v1.0.4-beta] - 2026-04-11
### 🛡️ The Thread-Safe & ABI Rescue Update

- **Thread-Safe Telemetry Engine:** Eradicated a severe data race condition in the Go Orchestrator (`main.go`). The `FuzzerStats` telemetry structure is now strictly protected, ensuring zero memory corruption between the high-speed fuzzing loop and the real-time TUI dashboard.
- **System V ABI Stack Alignment:** Patched a critical assembly injection flaw in `radon-cc.c` where the `pushq` instruction misaligned the target's stack by 8 bytes. Strict 16-byte stack boundary alignment is now enforced prior to invoking the `__radon_trace` trampoline, completely eliminating false-positive `SIGILL` and `SIGSEGV` crashes.
- **IPC Synchronization Lockdown:** Fixed a catastrophic communication breakdown in the Fork Server (`fork-server.c`). Removed a duplicated process ID write operation that was desynchronizing the Orchestrator's pipe reads, ensuring a 1:1 handshake ratio and restoring full fuzzer visibility.
- **Dynamic Compiler Resolution:** Eliminated hardcoded object linking paths (`radon-rt.o`, `radon-trace.o`) in the C compiler wrapper. `radon-cc` now dynamically resolves its absolute execution path at runtime, allowing the fuzzer suite to be utilized seamlessly from any system directory.
- **Modernized PRNG Seeding:** Refactored the Havoc mutation engine (`mutator.go`) to remove deprecated legacy global seed initializations (`rand.Seed`). The engine now utilizes modern Go randomized generation patterns for robust, warning-free payload synthesis.

## [v1.0.3-beta] - 2026-04-05
### ☢️ The POSIX Purge & IPC Lockdown Update

- **Professional CLI Experience:** Eradicated the default, unpolished command-line help interfaces. Both the Go Orchestrator (`radon`) and the C Compiler Wrapper (`radon-cc`) now feature custom, highly detailed terminal usage menus (`-h` / `--help`) that clearly define arguments, default paths, and practical examples.
- **POSIX Signal Translation:** Fixed a critical flaw where the Go Orchestrator misinterpreted target crashes. The Fork Server now correctly extracts signals via standard POSIX macros (`WIFSIGNALED`, `WTERMSIG`) and forwards standardized exit codes (e.g., `139` for `SIGSEGV`), ensuring 100% accurate crash triage.
- **IPC Pipe Leak / Zombie FD Lockdown:** Patched a severe stability vulnerability in the Fork Server. The fuzzer's communication pipes (`FORKSRV_CTRL_FD`, `FORKSRV_STATUS_FD`) are now strictly closed within the child process *before* `execv` is called. This prevents vulnerable target applications from hijacking or crashing the Fuzzer's internal nervous system.
- **Trampoline False-Positive Elimination:** Toughened the `radon-cc` assembly injection logic to prevent catastrophic `SIGILL` crashes. The tracer now strictly requires a colon (`:`) to confirm label definitions and utilizes an expanded blacklist to ignore non-executable labels like `.LFE` (Function End) and `.LC` (String Constants).
- **Zombie SHM Leak (IPC_RMID):** Resolved a stealthy memory leak where detached 64KB shared memory segments were not being destroyed by the OS. Explicitly defined and enforced the `IPC_RMID` command during the teardown sequence to guarantee absolute memory reclamation.
- **Runtime Panic Prevention:** Fixed a fatal bug in the Go Orchestrator (`main.go`) where calling `flag.Parse()` prematurely caused runtime panics when allocating the Fork Server engine path. The execution and CLI parsing sequence is now strictly ordered.

## [v1.0.2-beta] - 2026-03-29
### 🛡️ The Great Stabilizer & Red Zone Rescue Update

- **System V ABI Red Zone Protection:** Fixed a critical flaw in `radon-cc.c` where injected assembly trampolines clobbered the target's 128-byte Red Zone. Stack pointers are now safely shifted (`leaq -128(%rsp), %rsp`), preventing the tracer from corrupting local variables and causing false-positive `SIGSEGV` crashes.
- **Thread-Safe Corpus Orchestration:** Overhauled the Go Orchestrator's memory model. Implemented strict `sync.Mutex` locking mechanisms between the high-speed fuzzing loop and the TUI dashboard, eliminating fatal Goroutine data races and ensuring UI stability at maximum exec/s.
- **Catastrophic SHM Leak Resolved:** Patched a severe memory leak in `main.go` where fatal execution errors bypassed the `defer` cleanup routines. The 64KB Shared Memory coverage map is now strictly detached and destroyed upon failure, preventing OS-level RAM exhaustion.
- **Blind I/O Redirection Fix:** Corrected the initialization sequence in `fork-server.c`. Target payload descriptors are now verified *before* routing `stdout`/`stderr` to `/dev/null`, ensuring that payload loading failures are properly logged to the Orchestrator instead of failing silently.
- **Trampoline PRNG Collisions:** Fixed an issue in the compiler wrapper where parallel compilations occurring within the same second generated identical basic block IDs. The random seed is now strictly XOR'd with the Process ID (`time(NULL) ^ getpid()`) to guarantee globally unique edge mapping.
- **Dynamic Path Resolution:** Eradicated hardcoded execution paths across the codebase. The Orchestrator and Compiler now support dynamic routing via CLI arguments, allowing Radon to be executed seamlessly from any directory structure.

## [v1.0.1-beta] - 2026-03-27
### ☢️ Havoc Mutation Engine & I/O Optimization Update

- **Havoc Stacking Architecture (v1.0):** Completely overhauled the `mutator.go` engine. Replaced the legacy single-point mutation logic with a high-intensity "Havoc Stacking" pattern. The engine now applies 1-4 concurrent mutation strategies—including Magic Number injection (0xFFFFFFFF, INT_MAX/MIN), block overwriting, and cross-payload block swapping—to maximize code path discovery.
- **Zero-Disk I/O Pipeline (SSD Preservation):** Migrated the entire mutation-to-execution workflow from physical storage to a high-performance RAM-based architecture. By utilizing the Linux `tmpfs` (`/dev/shm`), Radon now eliminates SSD wear-and-tear and achieves near-zero latency during payload delivery to the target.
- **Atomic Assembly Instrumentation Fix:** Resolved a critical "Register Clobbering" vulnerability in `radon-cc.c`. Implemented manual stack preservation (`pushq/popq %rcx`) around the `__radon_trace` trampoline calls to prevent architectural side-effects and eliminate false-positive Segmentation Faults during instrumentation.
- **Target STDIN Routing (Stream-Aware):** Re-engineered the `fork-server.c` I/O redirection module. The execution engine now performs active `dup2` descriptor mapping to pipe mutated RAM-disk payloads directly into the target's `STDIN`, ensuring full compatibility with command-line utilities and interactive binaries.
- **Professional Metadata & Identity Mapping:** Standardized project identity and documentation structures. Integrated advanced `README.md` technical specifications and aligned the repository for enterprise-grade collaborative fuzzing workflows.

## [1.0.0-beta] - 2026-03-22

### 🚀 Added
- **Core Fuzzing Engine:** Initial release of the autonomous, coverage-guided fuzzing architecture.
- **Compiler Wrapper (`radon-cc`):** Intercepts standard `gcc` calls to seamlessly inject instrumentation into target binaries.
- **Pure Assembly Tracer (`radon-trace.S`):** Nanosecond-level execution edge tracking written in pure x86_64 Assembly without destroying CPU registers.
- **Go Orchestrator:** The main "brain" of the fuzzer, managing mutations, payload delivery, and coverage analysis.
- **High-Performance Fork Server:** OS-level process cloning mechanism in C to bypass `execve()` overhead and achieve massive executions per second.
- **Autonomous Feedback Loop:** Added genetic algorithm logic where Radon evaluates the 64KB Shared Memory bitmap to discover and save novel execution paths automatically.
- **Matrix-Style TUI:** Real-time terminal dashboard displaying execution speed, path discoveries, queue size, and crash metrics.
- **Auto-Seed Generation:** Smart initialization that automatically creates a default starting payload if the `input/` directory is empty.
- **Build System:** Added `build.sh` to compile C, Go, and Assembly components together seamlessly.

### 🛡️ Security
- Workspace isolation: Crashes and queues are strictly separated in the `fuzzer_workspace` directory to prevent data corruption during high-speed runs.
