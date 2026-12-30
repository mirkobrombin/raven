# Running x64 code on Apple Silicon

Raven runs Windows programs by executing their x86 and x64 code directly on an x86 CPU. On Apple Silicon, and later on Linux ARM64,
that code has to be translated. This note compares the ways to do that, using numbers measured on a MacBook Air M5 running macOS
27.2.1. It records the decision and the design of the translator in `native/translate/`.

Each claim carries a label:

- **PROVEN**: a command in this worktree produced the result. The raw data is in `build-translate/results/`.
- **INFERRED**: derived from sources. The source and the missing check are named.
- **NOT verified**: open.

## The model: native system libraries, translated application

Raven's own DLLs become ARM64 code. Only the application's x86 and x64 code is translated. That is Microsoft's ARM64EC model, with
Raven's DLLs in the role of the Arm64X system binaries.

The translator does not depend on where it runs. It touches the outside world through three interfaces:

| Interface | What it gives the translator |
|---|---|
| `GuestMemory` | Code bytes, the code map (native or x64), and watched pages |
| `CodeAllocator` | Where translated code is placed |
| The exit protocol (`ExitReason`, `CpuState`) | The way out to the runtime |

The process model is still open: in-process, or a VM under Hypervisor.framework. The same translated code fits either, because it
addresses guest memory at guest virtual addresses.

## Options compared

| | Own translator (`native/translate`) | FEX ARM64EC/WoW64 DLLs | Box64 | Rosetta 2 |
|---|---|---|---|---|
| Licence | Raven's | MIT (PROVEN, `fex/LICENSE`) | MIT (PROVEN, `box64/LICENSE`) | Proprietary OS component |
| Builds for the port | Yes, standalone CMake project, all 4 tests pass (PROVEN) | Windows DLLs: yes (PROVEN, see below). Unix side: no, `sys/prctl.h` (PROVEN). A native macOS build of FEX: configure refuses Darwin (PROVEN) | No: 577 compile errors on macOS, starting with `elf.h` and Linux `mcontext` (PROVEN) | Not a library |
| Runs part of an arm64 process | Yes, by design | Only under an ARM64EC ntdll that Raven would have to write | No (Linux userspace) | No (PROVEN, see below) |
| Translation speed | 487 ns per guest instruction, median (PROVEN) | First call minus a warm call: 33 to 90 µs per workload on Neoverse N2, ours 26 to 86 µs (PROVEN, Linux arm64 below) | n/a | n/a |
| entry.c loop, steady state | 371 ns per call with LDAPR/STLR, 1.15 times native (PROVEN) | Linux arm64: 1.29 times native; ours 1.06 there (PROVEN) | n/a | 268 ns, whole process translated (PROVEN) |
| Guest to native call | 1.5 ns (PROVEN) | NOT verified | n/a | No boundary |
| Lifetime on macOS | Raven's | Raven's, as a fork | n/a | General use ends with macOS 27; macOS 28 keeps a subset for older games (INFERRED from Apple's Rosetta page and Support 102527) |

### FEX

FEX was cloned at upstream HEAD be66e03d (2026-11-16). It was also checked out at 1cc4b93e (FEX-2607), the commit Proton and Bottles'
Soda aarch64 build use, into two local checkouts outside the repository.

Build results, with llvm-mingw 20261104 (clang 23.1.5):

- **HEAD.** `libarm64ecfex.dll` (ARM64EC, 5.5 MB) and `libwow64fex.dll` (ARM64, 5.0 MB) build with
  `-DTUNE_CPU=none`. Without that flag, configure reads `/proc/cpuinfo` (PROVEN).
- **FEX-2607.**
  - Two missing includes against this libc++: `std::strtoull` in `StringConv.h`, and `va_start` in `CRT/IO.cpp`. With
    `-include cstdlib -include cstdarg`, `libarm64ecfex.dll` builds (PROVEN).
  - `libwow64fex.dll` does not link: libc++'s `locale_win32.cpp` imports `GetACP` and `GetLocaleInfoEx`, and FEX links only ntdll
    (PROVEN).
  - The Soda build uses an older pinned toolchain (INFERRED).

What the DLLs need from Raven (PROVEN by `llvm-readobj` on the built DLLs; the lists are in `fex-eval/`):

- **Imports.** `libarm64ecfex.dll` at HEAD imports 126 functions from ntdll.dll: 36 `Nt*`, 55 `Rtl*`/`Ldr*` and 35 others, CRT
  functions (`memcpy`, `sprintf`, `wcs*`, `sin`/`cos`...) and `ProcessPendingCrossProcessEmulatorWork`. Among them are the ARM64-only
  `RtlIsEcCode` and `RtlWow64SuspendThread`. The FEX-2607 build has 120 imports: 31 `Nt*`, 53 `Rtl*`/`Ldr*` and 36 others, two of
  them from `api-ms-win-core-localization`. `libwow64fex.dll` at HEAD has 131: 38, 56 and 37.
- **WoW64 imports.** `libwow64fex.dll` adds `NtContinue`, `NtRaiseException`, `RtlWow64Get/SetThreadContext`,
  `RtlWow64GetCurrentCpuArea`, `__chkstk`, and the `wow64.dll` exports `Wow64SystemServiceEx` and
  `Wow64ProcessPendingCrossProcessItems`.
- **Emulator interface it exports.**
  - ARM64EC (`xtajit64` replacement): `ProcessInit`, `ProcessTerm`, `ThreadInit`, `ThreadTerm`, `BeginSimulation`, `ResetToConsistentState`,
    `NotifyMemoryAlloc/Free/Protect`, `NotifyMap/UnmapViewOfSection`, `BTCpu64FlushInstructionCache`, `FlushInstructionCacheHeavy`,
    `BTCpu64NotifyMemoryDirty`, `BTCpu64NotifyReadFile`, `BTCpu64IsProcessorFeaturePresent`, `UpdateProcessorInformation`.
  - Three DATA exports that ntdll's dispatcher jumps through: `DispatchJump`, `RetToEntryThunk` and `ExitToX64`.
  - WoW64: the 22 `BTCpu*` functions plus `__wine_get_unix_opcode`.
- **What it reads out of ntdll at run time** (source: `Source/Windows/ARM64EC/Module.cpp` and `Common/FEXUnixLib.cpp`):
  - The ARM64EC load-config metadata (`CHPEMetadataPointer`) and its redirection table, used to map x64 fast-forward stubs to native code.
  - `KiUserExceptionDispatcher`, used for exception delivery.
  - Either Wine's `__wine_syscall_dispatcher` and `__arm64ec_syscall_ffs`, or Windows' syscall stubs.
  - Optionally Wine's `__wine_unix_call_dispatcher` and `wine_get_version`.
- **The unix side** (`libarm64ecfex.so`/`libwow64fex.so` in Soda, `Source/Windows/UnixLib/FEXUnixLib.cpp`, 175 lines at
  FEX-2607). It holds six unix calls: hardware TSO (`prctl(PR_SET_MEM_MODEL)`), the kernel's unaligned-atomic emulation
  (`PR_ARM64_SET_UNALIGN_ATOMIC`), `madvise`, VMA naming, and two for the statistics shared memory. Nothing in it does JIT,
  signals or futexes: those reach FEX through ntdll. For macOS it fails on `sys/prctl.h` (PROVEN).
  - In Raven it would become a few native handlers. TSO: not supported in-process, and a vCPU's ACTLR_EL1.TSOEN in a VM.
    Unaligned atomics: no kernel switch, so FEX's own backpatching. `madvise`: as is. Naming and statistics: no-ops.
- **Code memory.** FEX allocates its code buffer as `PAGE_EXECUTE_READWRITE` (`AllocatorHooks.h`), then writes and runs it from the
  same thread without any switch. In a macOS process that fails (PROVEN, `build-translate/probe/rwx.c`): an RWX mapping without
  `MAP_JIT` is refused, and writing to a `MAP_JIT` page without `pthread_jit_write_protect_np(0)` raises SIGBUS. Whether the
  `allow-unsigned-executable-memory` entitlement changes this is NOT verified. FEX's 4 KiB page constant (`FEX_PAGE_SIZE`)
  against the host's 16 KiB pages is a second porting cost (PROVEN that `pagesize` prints 16384).
- **Upstream policy.** FEX's AGENTS.md restricts how contributions may be produced. Nothing here is meant for upstream, and no FEX code is copied into Raven.

Hosting FEX therefore means four pieces of work:

1. An ARM64X ntdll with CHPE metadata, x64 fast-forward stubs and the ARM64EC dispatcher (`check_icall`,
   `dispatch_call_no_redirect`, `dispatch_ret`).
2. The 120 to 130 functions above.
3. A FEX fork that switches W^X around its code writes and handles 16 KiB host pages, unless the process model is a VM with 4 KiB
   pages and RWX allowed in guest page tables.
4. Wine's unix-call ABI or a replacement for it.

That is what Bottles does on Linux ARM64 with Wine. On macOS it would be CodeWeavers' path, also with a fork (UNCERTAIN: the
external-facts note, section 3, has it only from a search snippet).

#### FEX as an engine inside Raven

Raven has its own loader and its own ntdll, so it would not use FEX the way Wine does. There are two ways to use FEX inside Raven.

**A. Load `libarm64ecfex.dll` as Wine does.**

- **What Raven provides:**
  - an ARM64EC-capable loader for ARM64X images: CHPE metadata, the redirection table, and the EC code bitmap that
    `RtlIsEcCode` answers from;
  - an ntdll exporting the 120 to 131 functions above, built as ARM64EC;
  - the dispatcher pieces ntdll owns (`check_icall`, `dispatch_call_no_redirect`, `dispatch_ret`), which jump to FEX's
    `DispatchJump`, `RetToEntryThunk` and `ExitToX64`;
  - syscall numbering FEX can find (Windows' stubs or Wine's `__arm64ec_syscall_ffs`);
  - `KiUserExceptionDispatcher` and `NtContinue` semantics for exceptions.
- **Entry points Raven calls:** `ProcessInit`, then per thread `ThreadInit` and `BeginSimulation`. The `Notify*` and
  `BTCpu64FlushInstructionCache` functions go on every memory change.
- **The unix side** becomes six native handlers in Raven, or none: FEX runs without its unix library (`UnixLib::Available()`
  is false).
- **macOS specifics.**
  - FEX's code buffer is RWX: in-process it needs a fork that switches W^X, or a VM.
  - FEX's code is ARM64EC, so it uses x18 as the TEB. In a macOS process every call out of it into Raven's macOS-facing code
    needs the custom-x18 toggle described below.

**B. Link FEXCore as a library and write Raven's own glue in place of `Source/Windows`.**

- FEXCore's interface is `FEXCore::Context` (`CreateNewContext`, `InitCore`, the thread entry), a `SyscallHandler` and a
  `SignalDelegator`. The Windows glue that drives it is 7,266 lines.
- This bypasses the ARM64EC ntdll entirely.
- FEXCore is 92,332 lines and its CMake refuses Darwin (PROVEN, `fex/build-macos-native.configure.log`: "Unsupported system type
  Darwin"). A native port means porting FEXCore's Linux host code (signals, `mmap` with 4 KiB pages, `/proc`) to macOS, as a fork.
  The maintainers have no macOS plans (external-facts, section 3).

**In-process on macOS: the W^X patch.** Either path in a macOS process needs FEX to keep its code in `MAP_JIT` memory and to switch the
current thread with `pthread_jit_write_protect_np` around every write to it. At FEX-2607 those writes sit in four places (INFERRED from
the instruction-cache flushes that follow them, `grep ClearICache|__builtin___clear_cache` in FEXCore, 13 sites):

| File | Sites | What it writes |
|---|---|---|
| `Interface/Core/JIT/JIT.cpp` | 5 | Emitting blocks and linking them |
| `Utils/ArchHelpers/Arm64.cpp` | 6 | Patching an unaligned atomic into a half-barrier sequence, from the SIGBUS handler |
| `Interface/Core/Dispatcher/Dispatcher.cpp` | 1 | The dispatcher |
| `Interface/Core/CodeCache.cpp` | 1 | Loading the code cache |

The allocation itself goes through `AllocatorHooks.h` (`PAGE_EXECUTE_READWRITE` on Windows, `mmap` on Linux) and would take
`MAP_JIT`.

- **Per thread works.** The switch is per thread, and FEX writes code on the thread that runs it, so this fits. The same holds for the
  backpatching, which runs in the faulting thread's signal handler.
- **The patch is small.** Wrap the 13 sites and change the one allocation.
- **The fork is the cost.** It has to follow every upstream change to those files, and upstream's AGENTS.md policy means the patch
  stays Raven's own.
- **16 KiB host pages.** FEX tracks code pages in 4 KiB units (`FEX_PAGE_SIZE`), but macOS protects 16 KiB at a time. That needs a
  second, larger change in its invalidation tracking (`InvalidationTracker` in the Windows layer, `mprotect` granules in FEXCore),
  NOT verified.

**How it weighs against our own translator on the same path (roadmap item 8):**

| | FEX path A | FEX path B | Own translator |
|---|---|---|---|
| Code Raven maintains | An ARM64EC loader and ntdll (new), plus a fork patch | Glue in the size of FEX's 7.3k-line Windows layer, plus a fork of 92k lines of FEXCore | About 5k lines today, growing with SSE/AVX/x87 |
| x86 coverage | Complete (SSE to AVX2, x87) | Complete | The integer subset, SSE and SSE2 ([sse.md](sse.md)), x87 without the transcendental instructions ([x87.md](x87.md)); see the limits |
| Effort to first app | Large: the ARM64EC loader and ntdll come before anything runs | Large: the Darwin port of FEXCore | Done for Raven's five simplest clients. AVX is the large remaining item; x87 runs in a software core ([x87.md](x87.md)) |
| Performance on the same workloads | Linux arm64 table below: 1.0 to 1.8 times native | Same engine as path A | Linux arm64 table below: 1.06 to 2.15 times native |

#### FEX against our translator on Linux arm64

FEX runs only on Linux and Windows, so the two engines were compared on GitHub's `ubuntu-24.04-arm` runners, in the private repository
`raven-macos-bench`. Workflow run 44287829572 is PROVEN; its raw CSVs, `cpu.txt` and logs are in
`build-translate/results/linux-arm64/run-44287829572/`.

**The machine.** Azure Neoverse N2, 2 vCPUs, kernel 7.0 (`cpu.txt`). It has `lrcpc`, `ilrcpc` (LRCPC2), `atomics` (LSE) and `flagm`.
It is not an M5, so only ratios to native count.

**The engines.**

- **FEX** at 1cc4b93e (FEX-2607, the Proton/Soda commit), built natively with its defaults (LTO, `TUNE_CPU=native`). Its `FEX` binary
  runs each workload as a freestanding static x86-64 ELF, with no root filesystem (PROVEN, `fex-smoke.txt`).
- **Raven's translator**, built for Linux arm64. Its tests pass there: decoder, emitter and all 14 runtime cases (PROVEN,
  `ours-ctest.log`). That also proves `platform_linux.cpp`, with the memfd mapped twice.
- **Native**, the baseline: the same C built by the system clang for arm64.

**The workloads** come from one source, `bench_harness.c` plus `testdata/workloads.c` and Raven's `testdata/native_cpu/entry.c`:

- entry.c's loop;
- bitwise CRC-32 over 4 KiB;
- FNV-1a over 32 KiB;
- an xorshift histogram (a load and a store per step).

**Method.**

- **Modes compared.** Ours: plain, LDAPR/STLR, DMB. FEX: `FEX_TSOENABLED=0`; TSO on, its default (LRCPC and LRCPC2 used); TSO on with
  `FEX_HOSTFEATURES=disablelrcpc,disablelrcpc2` (barriers).
- **Rounds.** 30 rounds. Each round runs every workload under every configuration once, interleaved. Each run records one first call,
  which includes translation or JIT, then one timed run of 20 to 2,000 calls.

Medians, as ratios to native (warm). Every warm row's stddev is under 6% of its median (largest: ours DMB on CRC-32, 5.8%); the
CSVs have p95 and stddev for every row.

| Workload | native ns | ours plain | ours LDAPR/STLR | ours DMB | FEX TSO off | FEX TSO on (LRCPC) | FEX TSO, no LRCPC |
|---|---|---|---|---|---|---|---|
| entry.c loop (per 1,000 steps) | 450 | 1.05 | **1.06** | 7.55 | 1.27 | **1.29** | 10.63 |
| CRC-32, 4 KiB | 13,456 | 1.79 | **1.77** | 1.77 | 1.39 | **1.41** | 1.40 |
| FNV-1a, 32 KiB | 29,441 | 1.14 | **1.16** | 2.57 | 1.00 | **1.00** | 1.00 |
| Histogram, 32,768 steps | 38,153 | 2.16 | **2.15** | 2.38 | 1.81 | **1.81** | 4.32 |

First call, translation or JIT included, as a ratio to native's first call (whose own stddev is large: page faults):

| Workload | ours LDAPR/STLR | FEX TSO on |
|---|---|---|
| entry.c | 2.18 (26.7 µs) | 2.72 (33.3 µs) |
| CRC-32 | 2.69 (77.4 µs) | 2.90 (83.4 µs) |
| FNV-1a | 2.70 (120.0 µs) | 2.69 (119.1 µs) |
| Histogram | 2.50 (120.7 µs) | 2.33 (112.4 µs) |

Our translator's own counter puts translation at 12.8 µs for entry's 38 guest instructions (338 ns each) and 54.8 µs for FNV's 308
(178 ns each) (`ours_translation.csv`).

What it says:

- **Steady state.**
  - On the store-and-reload loop (entry.c) ours is ahead: 1.06 against 1.29.
  - On the three compute kernels FEX is ahead: CRC-32 1.41 against 1.77, FNV 1.00 against 1.16, histogram 1.81 against 2.15.
  - FEX's multiblock JIT with register allocation produces tighter code than our block-at-a-time translator. Our gap on those kernels
    is code quality, not memory ordering: our plain and LDAPR/STLR rows match.
  - **Before** the register-copy removal (commit "use 32-bit registers in place...", run 44285513934 in `run-44285513934-before-copy-removal/`) the
    same kernels were 3.2, 1.16 and 4.36 times native on this machine. The same change on the M5 moved entry.c from 1.65 to 1.15
    times native. A wide core like the M5 hides extra instructions that the N2 does not.
- **Memory ordering.**
  - With LRCPC, both engines pay little for TSO on these kernels. Ours: plain against LDAPR/STLR within 2% (largest: FNV-1a, 1.7%).
    FEX: TSO on against off within 2%. Both are inside the run-to-run spread.
  - Without LRCPC, both fall back to barriers and lose a lot where memory traffic is dense: entry.c 7.6 (ours) and 10.6 (FEX), the
    histogram 2.4 (ours) and 4.3 (FEX).
  - On the M5 the same LDAPR/STLR cost is 38% on entry.c (macOS table above), so the N2 and M5 differ here: NOT verified why.
- **First-call cost** (translation or JIT) is about the same for both engines. Ours is 20% lower on entry.c, and the two are within
  8% of each other on the other three.

Weighed on the same path, roadmap item 8:

- FEX would bring complete x86 coverage today and better code on compute kernels.
- FEX would also bring an ARM64EC loader and ntdll to write (path A), or a Darwin port of 92k lines (path B). Either way it needs a
  maintained W^X and 16 KiB-page fork for in-process macOS.
- Our translator matches FEX's JIT cost and the TSO cost with LRCPC, and beats it on memory-bound loops. On the compute kernels it
  takes 16 to 26% longer than FEX. The next subsection breaks that gap down by source.

The decision stays with our own translator. The measured gap is in code generation, which is ours to improve. FEX's gap is
integration work that Raven would carry forever.

#### Where the gap comes from: the code each engine emits

Static analysis only, no timing. One iteration of each workload's hot loop was counted instruction by instruction and each host
instruction was put in one category. The listings:

- **Ours:** `translate_bench --dump-block` on the PE's loop block, LDAPR/STLR and plain modes. Only the steady path is counted: the
  block up to its conditional branch, plus the chained back-edge `b`. Exit stubs and the out-of-line misaligned paths are left out.
- **FEX:** `FEX_DISASSEMBLE=blocks` and `FEX_DUMPIR` at 1cc4b93e, TSO on and off. FEX compiles each workload function as one
  multiblock.
- **Native:** `llvm-objdump` of the arm64 build.

Ours was dumped at 71f465c2. Its translator, emitter and decoder sources are identical to the copy timed in run 44287829572
(PROVEN, file comparison). FEX's and native's listings come from workflow run 44291036149 on the same runner type. All listings and the counts
(`breakdown.csv`) are in `build-translate/results/linux-arm64/fex-dump-44291036149/`.

The categories:

| Category | Instructions counted |
|---|---|
| memory | Guest loads and stores |
| ordering | Ours: the alignment `and` and `cbnz` before an ordered access wider than a byte. FEX: the `nop` it places beside each such access, which it patches when the access faults misaligned |
| address | Instructions whose result is only used as a memory address, including rebuilding a constant address |
| flags | Flag state the loop never reads: ours' PF and AF sources (x13, x14) with their constant, and `cfinv`; FEX's AF copy (`mov x27`) |
| exit | The branches that close the iteration |
| moves | Register-to-register copies |
| constants | `mov`/`movk` of an immediate inside the loop |
| work | Everything else |

Loads and stores to the CPU state (x23 for ours, x28 for FEX) are zero in every loop for both engines. Every guest register stays in
a host register, so nothing spills (PROVEN, listings).

**Confound.** Ours runs the mingw PE (llvm-mingw clang 23). FEX runs the ELF built by Ubuntu's clang. The entry.c, FNV-1a and
histogram loops are the same instructions in both builds. The CRC-32 loop is 49 x86 instructions in the PE and 48 in the ELF,
scheduled differently (PROVEN, by diffing the two disassemblies).

**How the table counts.** Native's loops are not unrolled. Every count is therefore per x86 loop iteration: 5 entry.c steps, 1 CRC-32
byte, 4 FNV-1a bytes, or 2 histogram steps. Ours is in LDAPR/STLR mode and FEX has TSO on, the configurations timed in the table
above.

Host instructions per x86 loop iteration (host instructions per guest instruction in parentheses):

| Loop (guest instructions) | Engine | Total | memory | ordering | address | flags | exit | moves | constants | work | Instructions vs native | Time vs native |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| entry.c (17) | native | 30 | 10 | 0 | 0 | 0 | 5 | 0 | 0 | 15 | 1.00 | 1.00 |
| | ours | 37 (2.2) | 10 | 0 | 3 | 3 | 2 | 8 | 0 | 11 | 1.23 | 1.06 |
| | FEX | 57 (3.4) | 10 | 10 | 20 | 1 | 1 | 4 | 0 | 11 | 1.90 | 1.29 |
| CRC-32 (49 PE, 48 ELF) | native | 29 | 1 | 0 | 0 | 0 | 1 | 0 | 0 | 27 | 1.00 | 1.00 |
| | ours | 73 (1.5) | 1 | 0 | 1 | 2 | 2 | 10 | 18 | 39 | 2.52 | 1.77 |
| | FEX | 54 (1.1) | 1 | 0 | 1 | 1 | 1 | 0 | 12 | 38 | 1.86 | 1.41 |
| FNV-1a (15) | native | 24 | 4 | 0 | 0 | 0 | 4 | 0 | 0 | 16 | 1.00 | 1.00 |
| | ours | 30 (2.0) | 4 | 0 | 7 | 2 | 2 | 4 | 1 | 10 | 1.25 | 1.16 |
| | FEX | 19 (1.3) | 4 | 0 | 4 | 0 | 1 | 0 | 0 | 10 | 0.79 | 1.00 |
| Histogram (24) | native | 20 | 4 | 0 | 2 | 0 | 2 | 0 | 0 | 12 | 1.00 | 1.00 |
| | ours | 44 (1.8) | 4 | 8 | 4 | 3 | 2 | 6 | 0 | 17 | 2.20 | 2.15 |
| | FEX | 30 (1.3) | 4 | 4 | 4 | 0 | 1 | 0 | 0 | 17 | 1.50 | 1.81 |

Without ordering, the totals are:

- **Ours, plain:** entry.c 37, CRC-32 73, FNV-1a 27 (LDRB takes the offset that LDAPRB cannot), histogram 36.
- **FEX, TSO off:** entry.c 47, CRC-32 53, FNV-1a 18, histogram 22.

**Counts are not time.**

- **Where the counts agree with the timings.** On every loop the instruction ratio puts the two engines in the same order as the
  measured time.
- **Where they do not.** FEX's histogram loop is 22 instructions with TSO off and 30 with TSO on, and the two timings are within
  2%. Ours is 36 plain and 44 with LDAPR/STLR, and the timings are within 1%. On the N2 the alignment checks and FEX's `nop`s cost
  close to nothing, and loops like these are bound by dependency chains more than by instruction count (PROVEN for the counts and
  timings, INFERRED for the reason).

What each loop says:

- **Histogram (ours 2.15, FEX 1.81 times native).** The loop-carried path is the xorshift: three shift-and-xor pairs per step.
  - Native folds each pair into one `eor w, w, w, lsl #n`: 3 dependent instructions per step.
  - FEX emits a `lsl` and then an `eor`: 6.
  - Ours emits the x86 `mov`, the shift, then the `eor`: 9, of which 3 are copies that x86's two-operand form asks for.
  - The rest of our overhead is off that chain: the flag sources and `cfinv` (3), the second branch, and `inc dword ptr
    [rcx+4*rdx]` computing its address and alignment check twice, once for the load and once for the store.
  - So the gap to FEX is the 3 copies on the chain (INFERRED). Whether the N2 renames those copies away at no cost is NOT
    verified.
  - The gap to native would be the shifted-operand folding that neither translator does, but only if an `eor` with a shifted
    operand has the latency of a plain `eor` on the N2. That latency is NOT verified, so this half of the explanation is open.
- **CRC-32 (1.77 against 1.41).** This loop has no long serial chain, so the instruction count shows: 73 against FEX's 54 and
  native's 29.
  - **Constants (18).** 16 of them rebuild the 8 table constants every iteration; those values are not logical immediates. The
    other 2 are `and r9d, 1` and `cmp rcx, 0x1000`, which go through a scratch register although both encode as immediates.
  - **Copies (10).** 8 come from x86's `mov`-then-operate form. 2 come from results written to a scratch and copied back (`neg`,
    `inc`).
  - **FEX** also rebuilds constants inside the loop (12), but builds a repeated one only once.
  - **Native** hoists all of them and folds every `shl`/`sar 31` pair into `sbfx` or a shifted operand.
- **FNV-1a (1.16 against 1.00).** 30 against 19 and native's 24.
  - **Addresses (7).** Ours recomputes `r8 + rdx` before every load and adds the offset separately; FEX has 4, using LDAPURB's
    offset.
  - **Copies (4).** Each `imul` writes a scratch that is then copied back. Those copies sit on the `eor`-`mul` chain that bounds
    the loop.
  - **Flags and exit (4).** The flag sources and the second branch.
  - FEX's 19 instructions run at native's time with fewer instructions than native's 24. That points at the chain, not the count:
    our chain copies are the likely difference (INFERRED).
- **entry.c (1.06 against 1.29).** Ours is ahead.
  - **FEX** rebuilds the constant address of `observed` with `mov` and `movk` before each of the 10 accesses (20 instructions) and
    places a `nop` beside each.
  - **Ours** builds the address once per iteration into x7 (3 instructions). It spends 8 copies on the four `lea edx, [rcx+k]`,
    which go through the address register x16, and 3 on PF and AF sources that only the `ret` path after the loop could read.
  - For all three, store-to-load forwarding on `observed` likely sets the pace (INFERRED).

Which planned change removes what, counted in instructions per iteration from the table above. The effects are static counts, not
times, and are INFERRED:

| Change | What it removes | entry.c | CRC-32 | FNV-1a | Histogram |
|---|---|---|---|---|---|
| Register allocator, with SSA values and copy coalescing | The copies, including x86's `mov`-then-operate pairs, which become one three-operand instruction. Constants kept in spare registers across the loop, once the loop is translated as a unit | 0 | -10 copies, -16 constants | -4 | -6 |
| Multi-block translation, a loop or function as one unit | The second branch: a self back-edge becomes one `b.ne` to the loop head. x7 is built once before the loop. It also gives the other changes the loop to work on | -4 | -1 | -1 | -1 |
| Flag elimination with liveness across blocks | PF/AF sources and `cfinv`. They are dropped where the next block redefines the flags (FNV-1a and histogram: the code after the loop starts with `xor`). Where the loop exits to `ret` (entry.c, CRC-32), they move onto the exit edge | -3 | -2 | -2 | -3 |
| Address-mode folding | Histogram: one address and one alignment check for the read-modify-write. FNV-1a: one base `add`, then LDAPURB with an immediate offset (FEAT_LRCPC2: on the M5, PROVEN by `sysctl hw.optional.arm.FEAT_LRCPC2`, and on the N2, `ilrcpc`). entry.c: `lea` lowered to one `add w1, w0, #k` | -8 | 0 | -6 | -4 |

What none of the four removes:

- **Immediates the emitter misses.** `and #1` and `cmp #1, lsl #12` in CRC-32, and the `cmp` in FNV-1a: 3 instructions. This is a
  local fix in the emitter.
- **Results routed through a scratch.** 6 copies in CRC-32 and FNV-1a can be removed by writing to the destination directly, a
  local fix that needs no allocator. The table counts them under the register allocator.
- **Instruction combining:** shifted operands, and `lsl` with `asr #31` into `sbfx`. This is what native has and FEX does not. It
  shortens the histogram chain from 6 to 3 and removes 7 pairs in CRC-32. It belongs on the list after the allocator.
- **A block that loops to itself** can already chain its back-edge straight to its own head, past the x7 setup, with no
  multi-block translation: the same 4, 1, 1 and 1 instructions the table credits to multi-block translation.

With the four changes and the two local fixes, the counts would be (INFERRED):

| Loop | Ours now | Ours after | FEX | Native |
|---|---|---|---|---|
| entry.c | 37 | 22 | 57 | 30 |
| CRC-32 | 73 | 42 | 54 | 29 |
| FNV-1a | 30 | 16 | 19 | 24 |
| Histogram | 44 | 30 | 30 | 20 |

In the histogram and FNV-1a, the loop-carried chain would then match FEX's. In CRC-32, the count would fall below FEX's. Whether
the time follows is NOT verified until the quiet re-measure.

### Box64

MIT. Upstream has an ARM64EC variant (`wine/box64ec`) and a WoW64 one (`wine/wow64`), but the library itself is Linux userspace. A
native macOS configure succeeds. The build then stops with 577 errors (PROVEN, build log kept outside the repository):
303 of them are `elf.h` not found, the rest are Linux `ucontext`/`mcontext` layouts and `sched_getcpu`. The `box64ec` DLL was not
built (NOT verified).

### Rosetta

No supported way exists to run x86 code inside an arm64 process (PROVEN, `build-translate/probe/probe.c`):

- An arm64 process that maps x86 bytes and jumps to them gets SIGILL.
- `libRosettaRuntime` is an `MH_EXECUTE` arm64 binary that exports only `__mh_execute_header` and `___crashreporter_info__`: it has
  no API.
- Apple documents that a process is either all arm64 or all translated (INFERRED from external-facts section 1).

The supported partial uses are two:

- **A whole x86_64 process.** Its entry.c loop result is below.
- **Rosetta for Linux.** It runs inside a Virtualization.framework guest, not Hypervisor.framework.

Neither fits Raven's mixed model, and general Rosetta support ends after macOS 27.

`os_cross_arch_is_supported(OS_CROSS_ARCH_X86_64)` (macOS 26.6) only reports whether the kernel features a user-space
compatibility layer needs are present. It is no translator (PROVEN from `<os/arch/arm64.h>` in SDK 27.2).

## Measured numbers

The machine is a MacBook Air M5 on macOS 27.2.1. Each metric has 30 runs. The raw values are in `build-translate/results/*.csv` and
the summary is in `summary.csv`.

Run with `python3 native/translate/bench_run.py BUILD RESULTS notepad++.exe 30`, on AC power, after the register-copy removal
that the Linux runs prompted. `pmset` and `uptime` before and after the run are in `bench_conditions.txt`: AC attached both times,
load average 9 to 10 from other work. The entry.c rows interleave every configuration within each round. The benchmark threads ask
for `QOS_CLASS_USER_INTERACTIVE`. The previous run, before that change, is in `results/macos-prev/`: entry.c translated was 1.65
times native there.

| Metric | Median | p95 | Stddev |
|---|---|---|---|
| Translation, ns per guest instruction (linear sweep of Notepad++'s code, 1,176,615 instructions in 403,307 blocks; the time includes attempts that translate nothing and the decoding that skips them) | 487 | 826 | 135 |
| Translation, ns per block | 1,422 | 2,411 | 393 |
| Translate and place one block in the runtime, ns (cache write, W^X switch, icache flush, page watch) | 1,246 | 1,956 | 712 |
| Load one block from the ahead-of-time cache, ns | 591 | 924 | 213 |
| Whole Notepad++ image: translate, ms | 503 | 789 | 287 |
| Whole Notepad++ image: load from cache (44 MiB file), ms | 238 | 373 | 86 |
| entry.c, one call of 1,000 iterations, native arm64, ns | 322 | 330 | 5 |
| entry.c, x86_64 Mach-O under Rosetta, ns | 268 | 270 | 12 |
| entry.c translated, plain accesses (correct only with hardware TSO), ns | 268 | 270 | 3 |
| entry.c translated, LDAPR/STLR, ns | 371 | 376 | 5 |
| entry.c translated, DMB barriers, ns | 1,948 | 1,953 | 17 |
| Guest calls a native function and returns (api_loop: call through the IAT, thunk, native, ret), ns | 1.50 | 1.56 | 0.02 |
| Native code calls a guest function and returns (`Runtime::call`), ns | 9.6 | 15.7 | 2.6 |

What the numbers say:

- **Steady state with LDAPR/STLR is 1.15 times native and 1.38 times Rosetta** on entry.c's loop.
  - With plain accesses, which hardware TSO makes correct, the translated loop runs as fast as Rosetta's.
  - Rosetta and the plain translation both beat the native arm64 build. Why is NOT verified: the compilers emit different loops.
- **Memory ordering is now the visible cost on this loop.** LDAPR/STLR cost 38% over plain accesses (`entry.c` stores and reloads one
  global every step).
- **DMB barriers cost 5.3 times LDAPR/STLR.** LDAPR/STLR is the mode to use wherever the CPU has FEAT_LRCPC, as the M5 does.
- **Hardware TSO in a VM** would take the "plain" row: 28% faster than LDAPR/STLR on this loop in this run. On the N2 the two are
  within 2%, and the M5 figure awaits a quiet re-measure, so the hardware TSO bit is not planned (see Memory ordering). Notepad++'s sweep emits 474,933
  ordered accesses and 278,734 alignment checks out of 8.6 million host instructions, so real code pays the same kind of cost.
- **Translation emits 7.3 host instructions per guest instruction**, and the translator itself is unoptimized: it decodes the
  instruction after a block twice and allocates per block (INFERRED from the code, not profiled).
- **The ahead-of-time cache loads blocks 2.1 times faster than translating them.** Placing a block takes one W^X switch, one icache
  flush and one `mprotect`, likely the bulk of the load time (INFERRED, not profiled). Batching those per cache load is the next
  step.
- **Crossing into native code costs 1.5 ns** per call and return, including the loop around it and the native function. The register
  mapping is why no argument moves.
- **Calling into the guest costs about 10 ns**: the C++ dispatcher, the enter and exit trampolines, and saving 20 callee-saved
  registers.

## Decision

Write the translator, and keep FEX as the engine to measure against. The reasons, with the Linux arm64 comparison above:

1. **FEX is a bigger porting job.** Hosting FEX's DLLs means writing an ARM64X ntdll, the ARM64EC dispatcher, Wine's unix-call ABI
   or a substitute, and keeping a FEX fork for W^X and 16 KiB pages. Our own core is about 5,000 lines with its tests today:
   - it runs all five of Raven's simplest clients;
   - it matches Rosetta on 10,000 random instruction sequences: registers, memory and every defined flag except cmpxchg's
     non-ZF flags;
   - it produces translations for 95% of Notepad++'s code bytes in a linear sweep, a number that includes padding. Correctness is
     proven only on the clients and the random sequences.
2. **Raven controls the boundary.** The ARM64EC-like boundary below is Raven's own design, so the thunks can be as cheap as the
   register mapping allows.
3. **The core is OS-neutral C++20**, so it serves Linux ARM64 as well (roadmap item 8).

FEX is better today at breadth (SSE/AVX, x87, a code cache) and on compute kernels. Its first-call cost matches ours, and our
translator is ahead on the memory-bound loop. The runtime's outer interface should follow FEX's emulator interface (`BTCpu*`-style
notifications, `ProcessInit`/`ThreadInit`), so swapping engines stays possible. That is planned, not done.

## Register mapping

The mapping is Microsoft's ARM64EC one (https://learn.microsoft.com/en-us/windows/arm/arm64ec-abi), with two changes:

| x64 | AArch64 | x64 | AArch64 |
|---|---|---|---|
| RAX | x8 | R8 | x2 |
| RCX | x0 | R9 | x3 |
| RDX | x1 | R10 | x4 |
| RBX | x27 | R11 | x5 |
| **RSP** | **x28** (ARM64EC: sp) | R12 | x19 |
| **RBP** | **x24** (ARM64EC: x29) | R13 | x20 |
| RSI | x25 | R14 | x21 |
| RDI | x26 | R15 | x22 |

- **RSP is not sp.** x64 code leaves RSP at 8 modulo 16, and a load through a misaligned sp faults: SIGBUS, PROVEN by `probe.c`. The
  native thunk aligns into sp only when it calls out.
- **RBP is not x29.** macOS requires x29 to point at a valid frame record at all times (Apple's arm64 ABI page).
- **Both replacements** come from the registers ARM64EC forbids to native code (x13, x14, x23, x24, x28), which belong to the
  emulator.
- **The others.** x23 points at `CpuState`. x13 and x14 hold the PF and AF sources. x7 holds the block's last RIP-relative address.
  x6, x9 to x12 and x15 to x17 are scratch.
  x29 and x30 stay the host's.
- **x18.** It does not matter for translated x64 code. The TEB comes from `gs:`, which the translator reads from `CpuState.gs_base`,
  so it never touches x18. It matters only for native Windows ARM64 and ARM64EC code (see the boundary below).
- **Why this mapping.** RCX, RDX, R8 and R9 are already x0 to x3, and every x64 callee-saved register is AAPCS64 callee-saved. A call
  into native code therefore moves no register, and native code preserves everything the x64 caller expects. XMMn is vn, as in
  ARM64EC; XMM6 to XMM15, callee-saved in x64, are whole only through CpuState ([sse.md](sse.md)).

## Flags

- **SF, ZF and OF** are N, Z and V.
- **CF is C, possibly inverted.** After SUBS, C is the inverse of a borrow, so CF's sense depends on the last operation. The
  translator tracks the sense per instruction and emits `cfinv` (FEAT_FlagM) only when a reader needs the other sense or a block
  ends. At block boundaries C is always inverted, the form compares leave.
- **PF and AF** are lazy: only their sources are kept (x13 is the result, x14 the xor of the operands), and only when a later reader
  may exist.
- **Liveness.** A backward pass over each block drops all flag work whose flags are redefined before being read. At the end of a
  block every flag counts as read.
- **8- and 16-bit operations** run on operands shifted to the top of a W register, so N, Z, C and V come out for the narrow width.
- **inc and dec** keep CF with `rmif`.
- **Not supported yet: narrow `adc`/`sbb` and `cmovp`.** These end the block as `unsupported`, an explicit exit, never a wrong
  result.

The oracle test found two places where Rosetta differs from the SDM, Bochs and QEMU. An AMD EPYC agrees with those three in both
(PROVEN, [integer-gaps.md](integer-gaps.md)), and so does the translator:

- **`cmpxchg` flags.** Rosetta leaves the flags of destination minus accumulator, not of accumulator minus destination. Only the
  cases without `lock` across 16 bytes compare them all; the others compare ZF.
- **A 32-bit `cmpxchg` that succeeds** clears the upper half of RAX under Rosetta, and leaves it on x86.

## A guest access that faults

A load or store of translated code that finds no memory, or memory it may not use that way, must reach the guest as an exception at the
x64 instruction, with the registers as they were before it. Each block therefore carries its origins.

- **The table.** `TranslatedBlock::origins` gives every host word its x64 instruction and says where the guest's registers are while
  the word runs (`Origin::State`):
  - in their host registers, C as CF or as its inverse;
  - in `CpuState`, between x87 instructions that call the guest core one after the other;
  - in the fast form of an x87 run, where nothing has happened yet as far as `CpuState` and guest memory show. The thread goes on at the
    run's other form, which faults again at the right instruction.
- **Encoding.** Ranges of words, each with its length, its state and the distance to the instruction before, as variable-length
  integers. The translation cache stores them with the block, and `load_cache` stops at a block whose ranges do not cover its code. A
  cut file loads the blocks before the cut. Nothing checks a file's contents beyond that: a flipped bit can give a wrong rip as it can
  give wrong code.
- **In the guest core** the program counter says nothing about the x64 instruction, and the core keeps values of its own in
  callee-saved registers. So the way in stores all sixteen general registers, not only those the core may change, and the call's return
  address goes to `CpuState::core_return`.
- **Dropped blocks stay in the table.** A guest thread may still be in one: a store that rewrites code drops its own block.
- **The way out.** Whoever learns of the fault calls `Runtime::Thread::leave_at_fault` with the host registers, the address and the host's
  read or write: a signal handler, or `Vcpu::on_fault`. The run then ends through the exit trampoline with `ExitReason::memory_fault`, rip
  at the instruction and `exit_info` the address the CPU gave. `RunResult::rsp` has the guest's RSP, which `CpuState` loses when
  `Runtime::call` puts the caller's back. `Runtime::guest_instruction` finds the x64 instruction of any host address.
- **Read or write.** `RunResult::write` is what bit 1 of x86's error code would be, which an access violation passes on. The host's own
  answer (ESR_ELx's WnR) is not enough: an x64 instruction that reads and writes its operand faults here on the load, and x86 calls that
  a write. So do stores that ask for write access with an atomic first, which ARM reports as a read where nothing can be read. A range
  therefore also says whether the instruction writes its memory operand (`writes_memory`), and the fault is a write when either says so.
  `push`, `pop`, `call` and `movs` can have two operands in memory: for them the host's answer alone is right.

What the guest looks like then, compared with the state before the instruction:

- General registers, XMM, YMM, MXCSR, the x87 state and memory are the same. Going on at rip once the page is accessible leaves what a
  run without a fault leaves. A store in two parts across two pages (80 bits, 256 bits) asks for write access to the second page before it
  writes the first part.
- The address is the first byte of the operand on a page that faults, as on x86: a 256-bit load takes its lower half first, and a store
  asks for its first byte and then for the first one on the second page. A bit test, `maskmovdqu`, `fnstenv`, `fnsave` and `frstor` have
  another byte of the operand ("On x86 CPUs" below).
- **Flags no instruction reads before another sets them are not computed**, so they may have any value. Going on is still right, and a
  handler that prints or edits EFLAGS sees them wrong. Computing them at every access would undo the liveness pass.
- A `rep` string instruction and a gather keep the elements done, with RCX, RSI, RDI or the mask to match, as on x86. A mask element that
  selects nothing keeps its other bits until the gather ends; the EPYC had cleared them.
- `fnstenv` and `fnsave` may have stored part of their operand, and store it again.

PROVEN by `translate_memory_fault` (in this process, under each memory ordering) and `hvf_memory_fault` (in a vCPU, stage 1 and stage 2
faults): one instruction of each of 3794 shapes, from the decoder's corpus and from a walk through all opcodes, with its operand on an
unreadable page, on a read-only one and across two pages, one of them or both protected, after code that leaves C in either form. 19379
runs faulted in this process under each ordering, 18995 more with every block out of a cache file, and in the vCPU 19379 at stage 2 and
19394 at stage 1, no failure. With one line of the translator, the runtime or the vCPU undone the tests fail, for all but one of the first
80 changes in `fault-data/mutations.txt`; that one changes nothing a fault can see.

**Several threads.** The same two tests then run on four guest threads of one runtime: four vCPUs, two with their pages protected at each
stage, and, under `rcpc` alone, four threads of this process with a runner that only the test has. PROVEN, no failure:

- the cases on every thread at the same time, each thread with code, pages and registers of its own. Left to one thread are blocks out of
  a cache file, addresses never mapped, and the `lock adc` that lost a race;
- one block for all, 3000 times, each thread with the address of another instruction bad, or of none: all have their faults taken before
  any goes on, so that what one leaves in another's place shows every time;
- the same block 20000 times without waiting, while the threads drop its translation some 4900 times and run split locks. The vCPUs left
  the guest because another asked them to, 1300 to 11000 times: fewer the busier the machine.

The tests found no defect; a look at the code found one, the last but one under "Not covered" below. Eight changes that give one thread
another's state, or take the lock out of `leave_at_fault`, go unseen with one guest thread. With four the tests fail for seven, and
ThreadSanitizer reports the eighth, the lock (the last eight in `fault-data/mutations.txt`). It reports nothing in the code as it is, but
does not see the accesses of translated code.

**On x86 CPUs** (under Linux, with `native/translate/testdata/x86_fault_replay.c`: AMD EPYC 9V74 and 9V45 and Ryzen 9 3900X, what they
did differently in `fault-data/x86_replay.txt`; Intel Xeon Platinum 8370C and 8573C and Xeon E5-2680 v4,
`fault-data/x86_replay_intel.txt`): the same 33128 cases give 19613 page faults, 19379 of them where the translator has one. PROVEN on
the AMD CPUs:

- All are at the instruction the translator names, and at 19354 the registers, XMM, YMM, x87 state and memory are those it leaves,
  string instructions and gathers part way included. In 24 the operand of `fnstenv` or `fnsave` goes on to a page that faults: the
  translator has stored what comes before, the CPU nothing. The last one is the mask above.
- Read or write is the same in all. The tests hold every fault to the CPUs' answers, 991 kinds of case on which all agree
  (`testdata/x86_fault_access.txt`). With the host's own answer alone 3068 of the 19379 would fail (`w_host` in the mutations).
- The address is the same in 19084, all those of 256-bit operands among them. The others are operands of `bt` and its kin,
  `maskmovdqu`, `fnstenv`, `frstor` and `fnsave`: at most 7 bytes too high or 54 too low, and in the operand.
- In 234 cases x86 faults and the translator does not: "Not covered" below.
- Going on after the fault leaves the CPU with what no fault leaves, but for 36 cases of `fnstenv` and `fnsave`: 12 bytes, those with the
  address of the last x87 instruction and operand, are 0 (INFERRED: the signal's frame does not keep them).

The Xeons fault and raise #GP in the same cases as the AMD CPUs, with the same answers in `x86_fault_access.txt`. They differ in three
things (PROVEN), and in the first two the translator does as the AMD CPUs:

- At 65 faults more the state is another: `fstp` of 80 bits across two pages has written the bytes on the first (20 cases), and a gather
  has already written out in full the elements of its mask, and cleared the upper halves of mask and destination at 128 bits (45).
- In 42 cases more the address is another: with a masked load or store the Xeons can name a byte up to 15 further on.
- Going on in those 36 cases of `fnstenv` and `fnsave` leaves 3 bytes other than no fault does, 5 on the E5-2680 v4, where the AMD CPUs
  leave 7 (one fewer in one case on all).

The work found six defects in the code before it, all fixed with it:

- `cmp` with a small immediate whose flags nothing reads wrote the host's stack pointer;
- `push rsp` was an illegal instruction with `hardware` ordering, a vCPU's;
- `push`, `pop`, `leave`, `call`, `adc`, `sbb`, `rcl`, `rcr` and `frstor` had moved RSP, changed CF or loaded x87 state before an access
  that faulted;
- `push`, `pop`, `call`, `ret` and `leave` with an RSP that is not a multiple of 8 faulted under `rcpc`, for want of the alignment check;
- `fstp` of 80 bits across two pages wrote 8 bytes before the other 2 faulted. An x87 run that loads what it stores would then have gone
  on with a half written number;
- `lock adc` and `lock sbb` lost CF when their compare and swap found another value and the next one faulted.

**What it costs** (`fault-data/translate_cost.cpp` over `notepad++.exe`, CPU time, median of 20 runs, the builds running at the same time,
`fault-data/translate_cost.txt`; MacBook Air M5 in use, load average 55 to 123):

| Ordering | ns per block before | after | origins | host words per x64 instruction |
|---|---|---|---|---|
| `hardware` | 1538 (sd 25) | 1764 (sd 31), 1.15 times | 2.3 bytes per x64 instruction | 5.27, unchanged |
| `rcpc` | 1758 (sd 32) | 2065 (sd 38), 1.17 times | 3.1 bytes per x64 instruction | 6.76 before, 7.40 after |

- Of that, saying whether an instruction writes its operand is 1.02 times, 0.1 bytes per x64 instruction and no host word.
- The extra words under `rcpc` are the alignment checks of `push` and `pop`, not the table. The cache file `translate_bench` writes for
  that image under `rcpc` grows from 41.8 to 49.7 MiB.
- Translated code runs as fast as before: the fastest of 30 runs of seven workloads is within 1.2% (`fault-data/workloads.txt`, `ldot`
  and `lpoly` in a vCPU, whose core calls store more registers now, and four under `rcpc` in this process among them). The medians differ
  by up to 23% either way with the machine's load, so a smaller change would not show.

Not covered:

- Accesses the runtime makes itself (split locks, `xsave` and `xrstor`, the slow division, x87 instructions it runs): `CpuState::rip` is
  right, but a bad address is an error of the host.
- Native thunks and ARM64EC stubs that read or write the guest's stack: `leave_at_fault` returns false.
- `prefetch` hints, `nop` with a memory operand, and `rcl` or `rcr` of 8 or 16 bits by an immediate that rotates all the way round have no
  host access. x86 would fault on the last. A bit test touches the byte with the bit alone, `fldenv` skips the last fields and a shift
  or rotate by 0, from CL or an immediate, does nothing, where x86 may fault.
- An operand that begins at a canonical address and ends at one that is not ("Addresses that are not canonical" below) is a page fault at
  its beginning, where x86 raises #GP or #SS for most instructions (PROVEN, `fault-data/canonical_edge.txt`: in 2559 of 2628 cases on
  AMD CPUs and 2576 on an Intel one, which disagree about masked moves of 32 bytes, `maskmovdqu` and `movsxd`). Windows keeps the
  last 64 KiB below 2^47 inaccessible (INFERRED), so a program has no memory such an operand could begin in.
- A branch to an address that is not canonical ends at the target, as one to any address without code. x86 raises #GP (INFERRED).
- `Runtime::Thread::run` decodes the instruction again to say which exception it raised (`FaultKind`). If another thread has rewritten it
  since, the answer is about the new one: with the rewrite forced at that moment an #SS came back as #GP (tried once by hand, no test has
  it). Page faults do not depend on it.
- Turning the exit into a Windows exception.

**Operands that are not aligned.** x86 raises #GP, whatever the page allows, for a 16-byte memory operand of a legacy SSE instruction
that is not on a multiple of 16, but for movups, movupd, movdqu, lddqu, the string compares and `maskmovdqu`. Of the VEX instructions
only the aligned moves do (vmovaps, vmovapd, vmovdqa, vmovntps, vmovntpd, vmovntdq, vmovntdqa), for 16 or 32 bytes. The run then ends
with `ExitReason::fault` and `FaultKind::general_protection` at the instruction, before anything changed; the flags nothing reads are as
unknown as at a page fault. `operand_alignment` says which instructions and how much.

- **The check** is an `and` and a `cbnz` before the first access, with an `add` when the displacement is no multiple of the operand's
  size. An address the translator knows needs none, nor does an access whose base register an earlier check in the block has covered and
  nothing has written since (`BlockTranslator::aligned`): of the registers a prologue saves with movaps, the first is checked.
- An aligned 256-bit store lies on one page, so it no longer asks for write access first.

PROVEN by the same two tests: 3518 runs raise #GP under each ordering, out of a cache file and in the vCPU too, with the operand on
accessible pages and on protected ones, and through gs with a base that is no multiple of 16. The Ryzen and the Xeon E5-2680 v4 raise it in
the same 3518 cases, with the same registers and memory, and in no other. So do the other four CPUs, but for 63 cases of `ldmxcsr`, which
loaded reserved bits when they ran. The tests take which instructions do it from the CPUs' answers (175 kinds of case, "aligned" in
`testdata/x86_fault_access.txt`), not from `operand_alignment`.

What this and the exact address cost together: 0.4% more host words over `notepad++.exe` under `hardware` and 0.3% under `rcpc`, 1.03 and
1.02 times the translation time, a cache file of 49.8 MiB instead of 49.7 (`fault-data/translate_cost.txt`). In a vCPU, the fastest of 30
runs of `fault-data/operand_cost.c` (`fault-data/operand_cost.txt`, load average about 40):

- the check: a loop over three aligned streams with one vector per iteration takes 1.62 times as long, the same loop unrolled four times,
  where one check per stream is left, 0.99;
- the exact address: a copy and an addition of 32 bytes at a time that are not aligned, which have no check, take 1.04 and 1.03.

**Addresses that are not canonical.** x86 looks at no page for an address whose bits 63 to 47 are not all the same. It raises #GP, or #SS
for an access through the stack's segment: what `push`, `pop`, `call`, `ret`, `leave`, `pushfq` and `popfq` do at RSP, and an operand whose
base is RSP or RBP, unless the instruction names FS or GS. Any other segment prefix changes nothing.

- The host faults on such an address too, so translated code has no check for it. `Runtime::Thread::run` sees that the address of a memory
  fault is not canonical and ends the run with `ExitReason::fault` and `FaultKind::general_protection` or `FaultKind::stack` instead. Of
  the two accesses of a `push`, `pop` or `call` with an operand in memory, it was the stack's if the fault is a write (`push`, `call`) or a
  read (`pop`).
- The guest's memory must lie below 2^47, as a Windows program's does. Linux on ARM64 also gives out higher addresses (PROVEN,
  `fault-data/linux_address.c`), and a page fault there would end as #GP.
- In this process the CPU ignores bits 63 to 56 of an address, so one that is wrong there alone reaches the memory at the other bits. A
  vCPU does not ignore them.
- A signal handler under Linux on ARM64 gets an address that is wrong in its top byte alone without that byte, so as one that is
  canonical, unless it asks for it (`SA_EXPOSE_TAGBITS`; PROVEN on kernel 6.8, the same file).

**Reserved bits of MXCSR.** `ldmxcsr` and `vldmxcsr` with a bit above 15 set end the run the same way, MXCSR as it was, for two host
instructions more. An AMD CPU has bit 17 and takes it; the translator raises #GP, as an Intel CPU, which `cpuid` says this is.

PROVEN by the same two tests, for every shape of the corpus but those relative to RIP, `mov` with every base register under every segment
prefix, the string instructions, everything that uses the stack, and each reserved bit of MXCSR: 6274 runs raise #GP or #SS under each
ordering in this process and 9314 in the vCPU, where addresses with only the top byte wrong count too. At a canonical address with no
memory they stay page faults. All the 6274 but one failed before. Which exception it is comes from the CPUs again
(`testdata/x86_fault_access.txt`): the Ryzen and the Xeon E5-2680 v4 give the same answer for all 275 kinds of case but bit 17. The other
two Xeons have 57-bit addresses, of which more are canonical, so the replay leaves these cases out there (PROVEN, raven-macos-bench runs
51600491711 and 51601270695). The replay compares with this process, whose CPU does not see the 3075 cases of 9337 with only the top byte
wrong. In the other 6262 the Xeon ends as the translator does and the Ryzen in all but the two of bit 17, with the same registers and
memory, but on the Xeon in 28 cases of a gather (the first difference above).

## Memory ordering (TSO)

`TranslatorOptions::ordering` picks how ordered accesses are emitted, and `TranslationStats` counts every barrier and ordered access:

| Mode | Load | Store | Used when |
|---|---|---|---|
| `hardware` | `ldr` | `str` | The CPU runs in TSO mode |
| `rcpc` (default) | `ldapr` | `stlr` | FEAT_LRCPC, present on M5 (PROVEN, `sysctl hw.optional`) |
| `barriers` | `ldr; dmb ishld` | `dmb ishst; str` | No LRCPC |

- **Alignment.** LDAPR and STLR fault on a misaligned address; x86 does not. The oracle test crashed on exactly this before the fix
  (PROVEN, `semantics_test_failing.txt`). Every ordered access wider than a byte now tests its alignment and takes an out-of-line
  `ldr`/`str` plus barrier when misaligned, `push` and `pop` included. That costs two instructions per access: 415,083 checks across
  Notepad++'s code (`translate_bench`, before `push` and `pop` 278,980).
- **Stack accesses** can skip ordering with `order_stack = false`. It is off by default because another thread may read a stack it
  was handed a pointer into.
- **Locked operations** use LSE atomics with acquire and release semantics (`casal`, `ldaddal`, `swpal`). A split lock, meaning a
  misaligned locked access, is not handled (NOT verified, faults).

The spikes in `spikes/results/litmus_*` give two branches:

- **In-process on macOS.** No public interface turns on TSO for a native thread. A native arm64 litmus run shows message-passing
  reorderings (PROVEN by the spike). The translator must use `rcpc`. Its cost is the gap between `entry_translated_ldapr_stlr` and
  `entry_translated_plain` below.
- **In a Hypervisor.framework VM.** A vCPU with ACTLR_EL1.EnTSO set shows zero reorderings in the same litmus (PROVEN by the spike,
  `litmus_vm_tso1`). Code translated with `hardware` ordering is then correct and as fast as the plain row. Translation itself does
  not change: the mode is one option.

**The hardware TSO bit is not needed.**

- On the N2, LDAPR/STLR runs within 2% of plain accesses on all four workloads (PROVEN, run 44287829572). The largest
  difference is FNV-1a at 1.7%, inside the run-to-run spread. `push` and `pop` had no alignment check then; with it the N2 was not
  measured.
- `rcpc` therefore stays the default, both in-process and in a VM.
- On the M5, the earlier macOS run measured 38% on entry.c. A quiet re-measure is pending, so the M5 cost is NOT verified as final.
- The cross-architecture entitlement is kept for mapping guest memory below 4 GB, not for TSO. That is the project's position for
  this work. The below-4 GB mapping itself is NOT verified here.

## The native and translated boundary

Names follow Microsoft's: an *entry thunk* takes an x64 caller into native code, and an *exit thunk* takes a native caller into x64
code.

- **x64 calls a Raven native function** (`native_thunk`, the entry thunk, PROVEN by the `startup`, `api_loop` and `arguments_client`
  tests).
  - The IAT holds native addresses, as on ARM64EC.
  - An indirect call misses the lookup table once. The dispatcher asks `GuestMemory::is_native`, the analogue of the EC code
    bitmap, and installs the function's thunk as the target.
  - From then on the call costs one table probe.
  - The thunk stores RSP for callbacks, loads arguments five to eight from the x64 stack into x4 to x7, calls the function, moves x0
    to RAX, checks the stop flag (`ExitProcess`) and returns as `ret` does.
  - Nothing else moves, thanks to the register mapping.
  - Each thunk is generated per signature (integer argument count today). Float arguments, which take XMM0 to XMM3 by position in x64
    and the next free v register in AAPCS64, are not done yet.
- **Native code calls x64** (`Runtime::call`, the exit thunk, PROVEN by the `callback` test: a native function called from guest code
  calls back into guest code 1,000 times).
  - It pushes a return address that the lookup table maps to a stub, which exits with `returned`.
  - Nested calls keep the outer run's host frame and RIP.
- **Fast-forward sequences.** The x64 stubs of Raven's exports are what a hooking program patches. If an export's first bytes are
  still the stub, the code map sends the call to native code directly. Once a hook rewrites them, the bytes are x64 code and get
  translated, as on ARM64EC. Code writes are watched, so a patch is noticed.
- **CHPE-like metadata for Raven's DLLs.** Each native export needs a record of its x64-visible entry (the fast-forward stub), the
  native address, and a signature id that picks the thunk. The CHPE metadata in an ARM64EC image's load config holds this. Raven's
  build can emit it as a table beside each DLL's exports, so that no thunk has to be generated at load time.
- **Native Windows ARM64 and ARM64EC code** (not translated) uses x18 as the TEB.
  - macOS 26.4+ has `os_set_custom_x18_abi_enabled` (PROVEN present in SDK 27.2 `<os/arch/arm64.h>`). While it is on, x18 is a
    general register for the thread, but the thread must not call any macOS library code, and each toggle destroys x18's value.
  - Raven's own ARM64 code serving an API call needs no toggle: it never reads x18 and never calls macOS while it runs Windows-ABI
    code, so the thread stays in custom mode.
  - A toggle is needed only where Raven's runtime calls into macOS (file, Metal, AppKit). That means two toggles per such API call:
    off, then on again with x18 reloaded from the thread's TEB pointer.
  - Calls into macOS are batched on the host side of the boundary, so one guest API call costs at most one off/on pair, and calls
    served entirely by Raven's ARM64 code cost none.
  - Signals must be masked or their handlers must check `os_custom_x18_abi_enabled()`.
  - Translated x64 code never needs the mode.
  - The cost per toggle is being measured by the spike stream (NOT verified here).

## Ahead-of-time cache

- **Code moves as a blob.** Translated code holds no absolute host address. The exit trampoline and the lookup table come from
  `CpuState` through x23, chain exits start as branches to their own stubs, and guest addresses are immediates. A block can therefore
  be written to disk and loaded anywhere.
- **Placement.** Cached blocks run from a different place in the code cache than where they were first translated (PROVEN by the
  `ahead-of-time cache` test).
- **The key** covers the image bytes, the base it was mapped at, the translator version and the options that change code (ordering,
  stack ordering, block size).
  - This deviates from keying by RVA: blocks embed guest addresses as immediates, so an image mapped at another base misses the cache.
  - The plan is to store blocks by RVA with a fixup list for each guest-address immediate (`mov_imm` sites), and apply the delta on
    load as a base relocation does.
- **Loading.** A cache with another key loads nothing (PROVEN by the `ahead-of-time cache` test).
- **Chains** are not stored. They are re-made lazily on the first run.
- **Hashing.** It uses FNV-1a today. A shipped cache should use SHA-256 over the image, as Raven's authenticode code already has.
- **Coverage.** A cache is filled by the blocks one run translated, or by an ahead-of-time sweep (`Runtime::translate_ahead`, which
  the bench runs over a whole image).
- **Future work.** The function starts in `.pdata` are better roots than a linear sweep, and exports and the entry point should be
  added too.

## Self-modifying and generated code (JIT engines)

- **Watching.** Each translated block's guest pages are watched through `GuestMemory::watch_code`. In-process that is `mprotect`
  read-only; in a VM it would be the stage-2 or guest page tables.
- **On a write fault** the runtime drops every block of the page:
  - incoming chains are restored to their stubs;
  - lookup entries are cleared;
  - the page is unprotected and the write retried.
  - PROVEN for a write from native code (rewriting an immediate changes the result from 73 to 42), and for a store from translated
    code: `rewrite.exe` rewrites an instruction of its own and runs it again (the `self-modifying code, guest write` case).
- **16 KiB host pages against 4 KiB PE sections.** A data write next to code in the same 16 KiB page throws away that page's
  translations.
  - In-process, the plan for hot pages is the one FEX and Rosetta use. A page that is invalidated repeatedly switches to
    checksum validation: translations keep a hash of their guest bytes, checked on entry, and the page stays writable.
  - In a VM with a 4 KiB IPA granule (macOS 26+) the problem shrinks to the PE's own granularity.
- **JIT engines** (.NET, V8, LuaJIT) allocate RWX memory and write code continuously. The same mechanism applies:
  - the `NtProtectVirtualMemory` and `FlushInstructionCache` notifications (FEX's `NotifyMemoryProtect` and
    `BTCpu64FlushInstructionCache` equivalents) drop translations eagerly;
  - pages that keep toggling switch to the checksum mode.
- **Limit.** Translations are not freed until the cache is reset. The code that just wrote may still be running its old block on
  the way out.

## WoW64 (32-bit x86)

The decoder handles 64-bit mode only today. The plan:

1. Add a 32-bit mode to the decoder: no REX, the inc/dec short forms at 40 to 4F, 16- and 32-bit addressing.
2. Keep the eight x86 registers in the same host registers as their x64 counterparts.
3. Zero-extend every guest address computation to 32 bits (`mov w16, w16`; the `address_size == 4` path exists already).
4. Add a WoW64-style CPU interface: `BTCpuSimulate`, `BTCpuGetContext`/`SetContext` and the `Wow64SystemServiceEx` call-out, so that
   32-bit code reaches Raven's 64-bit native thunks through the same boundary.

x87 runs in an exact 80-bit software core inside the guest ([x87.md](x87.md)); 32-bit code uses it for every `float` and `double`, so
its cost per instruction matters far more there than for x64.

## What runs on Linux ARM64 unchanged

- **Unchanged:** the decoder, the emitter, the translator, the runtime (dispatch, chaining, lookup table, thunks, invalidation, AOT
  cache), the tests' oracles for the decoder and emitter, and the `GuestMemory`/`CodeAllocator` interfaces.
- **Per-OS:** only `platform_*.cpp`. Linux uses one memfd mapped twice, writable and executable, so no switch is needed.
  On a Linux arm64 runner the whole project builds and its decoder, emitter and runtime tests pass (PROVEN, run 44287829572,
  `ours-ctest.log`). It needs LLVM 20 or later: the objdump of 18.1.3 and 19.1.7 fails the decoder's test, those of 20.1.8, 21.1.8,
  22.1.8 and 23.1.5 pass it (PROVEN, Ubuntu 24.04 on ARM64).
- **x18:** it is free on Linux, which removes the custom-ABI toggle question.
- **TSO:** upstream Linux has no TSO switch, so `rcpc` stays the default. Apple's kernel patch adds `PR_SET_MEM_MODEL` on Apple
  hardware.
- **The semantics oracle** needs an x86 machine or QEMU to produce its results file there. It is built only on macOS today.

## Limits of the current core

- **Not translated yet** (PROVEN at `a80120b0` by asking `translates()` about one encoding of each, less `cmpxchg8b`, translated since;
  what is translated is in [sse.md](sse.md), [avx.md](avx.md), [integer-gaps.md](integer-gaps.md) and [x87.md](x87.md)):
  - integer: `shld` and `shrd`, `bswap`, `movbe`, `movnti`, `adcx`, 16-bit `push`, `pop`, `pushf`, `tzcnt` and `lzcnt`,
    8- and 16-bit shifts by an immediate beyond their width, `cmovp` and `cmovnp`;
  - control flow and flags: `jrcxz`, `jecxz`, `loop`, `enter`, `clc`, `stc`, `cmc`;
  - strings: `scas`, `cmps`, `lods`, `xlat`, and `stos` and `movs` with a 32-bit address;
  - fences and hints: `mfence`, `lfence`, `sfence`, `clflush`, the prefetches of `0F 18`;
  - `rdtsc`, `rdtscp`, `rdrand`, RTM;
  - MMX, and the forms of SSE to SSSE3 on MMX registers;
  - `fxsave`, `fxrstor`, `xsaveopt`, `xsavec`;
  - the x87 transcendental instructions, `fbld` and `fbstp`;
  - F16C, AES-NI, PCLMULQDQ, SHA and AVX-512.

  Each ends the block with an `unsupported` exit that names the instruction's address. The list is of what was asked, not of the whole
  instruction set.
- **Native thunks:** integer arguments only, up to eight. They store XMM0 to XMM15 and MXCSR in CpuState, run the function with the
  host's FPCR and load XMM6 to XMM15 back after it ([sse.md](sse.md)).
- **Threads:** in a VM a runtime has as many guest threads as there are vCPUs, each with its own `CpuState`. They run translated code at
  the same time; translating, chaining and dropping blocks happen one at a time under the runtime's lock, and a drop makes every other
  vCPU leave the guest (`Runtime::code_written`). In this process a runtime runs its first thread alone. Not there yet:
  - more guest threads than vCPUs;
  - changing a page's access while vCPUs run: `Vm::set_access` does no TLB maintenance.
- **Test-only process model:** `TestProcess` (test-only) maps images with `mmap` hints and handles code-write faults in a SIGSEGV/SIGBUS
  handler. Invalidation running inside that handler is safe only because the fault comes from translated code. The final process
  model replaces it.
