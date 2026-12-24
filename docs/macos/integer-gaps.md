# Integer instructions the translator refuses in real code

Which instructions `translates()` refuses in code that can run, grouped by mnemonic and operand form, and how many functions
contain each group: the code paths each gap blocks, and the groups translated since. Labels are those of
[translation.md](translation.md): **PROVEN** (a command produced the result), **INFERRED** (derived; the missing check is named),
**NOT verified**. The census is of the translator at `29944434` (translator_version 23); [What is translated now](#what-is-translated-now)
is at `a3d7075a` (translator_version 31), its groups 6 to 8 at translator_version 41, group 9 at 42. MacBook Air M5, macOS 27.2.1,
llvm-mingw 20261104.

## How it is counted

`docs/macos/integer-data/integer_reach.py READOBJ DECODER_TEST CORPUS OUT IMAGE...`:

- **The instructions** are `x86_corpus.py`'s corpus of each image: llvm-objdump's text of its code sections, the decoder's
  reference corpus.
- **Reachable** is as in `x87_reach.py` and `avx_reach.py`: from the `.pdata` function starts, the entry point and the exports,
  through direct branches, direct calls and fall-through, stopping at ret, jmp, int3, ud2 and hlt. Indirect jumps and calls are not
  followed, so it is a lower bound of what can run, and code reached only through function pointers or jump tables outside `.pdata`
  counts as unreachable (INFERRED from the walk; how much that is was not measured).
- **Refused** is what `translates()` says no to: `x86_decoder_test` with `RAVEN_REFUSED` set lists every such instruction
  (`6b572540`). The script runs it on the whole corpus (linear) and on the reachable instructions alone.
- **The form** is the mnemonic with its prefixes (lock, rep) and the kind and size of each operand, from LLVM's text: `r32`, `m64`,
  `imm`, `cl`, a segment override. LLVM prints the implicit `es:[rdi]` of the string instructions, so `es:` there is not an
  override.
- **A function** runs from a `.pdata` start, a direct call target, the entry point or an export to the next one: leaf functions have
  no `.pdata` entry, so call targets count too. Funclets and tail-merged code may split or join functions: the function counts
  are approximate (INFERRED).

## Linear against reachable

PROVEN (the script on the corpus of these images):

| Image | Instructions (linear) | Reachable | Refused, linear | Refused, reachable |
|---|---|---|---|---|
| notepad++.exe | 1228590 | 992817 | 5975 | 3675 |
| GUP.exe | 282915 | 237994 | 1402 | 858 |
| NppConverter.dll | 35972 | 32642 | 228 | 203 |
| NppExport.dll | 24750 | 22656 | 128 | 124 |
| mimeTools.dll | 22231 | 20014 | 83 | 79 |
| nppPluginList.dll | 15306 | 13634 | 94 | 69 |
| **all six** | | | **7910** | **5008, in 1772 functions** |

Of Notepad++'s 5975 linear refusals, 3675 are reachable and 2300 are not: data decoded as code, padding, or code reached only
indirectly (which of the three was not split). `in` 109, `out` 97, `lodsd` 103 and `movabs` 73 are refused linearly and none of
them reachably (PROVEN); that they are data decoded as code is INFERRED (user-mode code has no use for port I/O). The linear sweep
overstates Notepad++'s gaps by more than a third (2300 of 5975).

## The gaps, ranked by the functions they block

Notepad++, GUP and the four plugins together (PROVEN: the counts; the size is an estimate):

| # | Group | Instructions | Functions | Size |
|---|---|---|---|---|
| 1 | `imul r64` (one operand, RDX:RAX) | 751 | 342 | medium: a 128-bit product (smulh), CF and OF |
| 2 | `bts r32, imm` | 546 | 211 | medium: bit test and set, CF from the bit |
| 3 | `bt r32, imm` | 489 | 207 | medium: CF from one bit, other flags undefined |
| 4 | `bt r64, r64` | 416 | 197 | medium: the bit index modulo 64 |
| 5 | `mul r64` (RDX:RAX) | 193 | 108 | medium: umulh, CF and OF |
| 6 | `lock inc m32` | 140 | 83 | medium: an atomic add that keeps the result for SF, ZF, OF (CF kept) |
| 7 | `bt r32, r32` | 134 | 76 | medium, as 4 |
| 8 | `mul r32` (EDX:EAX) | 177 | 71 | medium, as 5 |
| 9 | `btr r32, imm` | 168 | 71 | medium, as 2 |
| 10 | `bt r64, imm` | 92 | 61 | medium, as 3 |
| 11 | `imul r32` (one operand) | 114 | 57 | medium, as 1 |
| 12 | `ror r64, cl` | 106 | 57 | trivial: the shifts by cl extended, CF and OF of a rotate |
| 13 | `div r64` | 79 | 57 | large: #DE on a zero divisor or a quotient that overflows, which needs exception delivery |
| 14 | `rep stosw es:m16, r16` | 66 | 53 | large: a rep string op (count, direction flag, a fault part way) |
| 15 | `bts r32, r32` | 291 | 49 | medium, as 2 |

Then, with fewer functions each: `int 0x29` 40 in 40 (`__fastfail`, every one `int 0x29`: large, a system call into the kernel's
fail-fast path), `bsf r32, r32` 54 in 38 and `bsr` 33 in 19 (medium: ZF and the destination kept for a zero source), `lock or m32,
imm` 48 in 32 and `lock and m32, imm` 29 in 24 (medium, as 6), `div r32` 34 in 29, `idiv r64` 50 in 28 and `idiv r32` 19 in 15
(large, as 13), the 8- and 16-bit `sbb` and the 8- and 16-bit shifts by cl (trivial: the 32- and 64-bit forms extended), `rol` and
`ror r32, imm` (179 `ror` in only 6 functions: hashing code), the memory bit-string forms `bts m32, imm` 44 in 12 and `btr m64,
imm` 12 in 6 (medium; a register bit offset into memory, `bts m32, r32` 7 in 7, can address far beyond the operand: medium too),
and the other `rep stos` and `rep movs` (large). The full list is the script's output.

What this says (INFERRED from the table):

- **Five groups block most paths:** one-operand `imul` and `mul` (rows 1, 5, 8, 11: 578 function entries) and the register `bt`
  family (rows 2-4, 7, 9, 10, 15: 872). All are register-only with simple flags; none needs a new mechanism.
- **`lock` RMW forms beyond xadd and cmpxchg** (inc, dec, or, and, add on memory) are the next group, and the only atomic one.
- **The large items are few and localized:** division (#DE), the rep string ops and `int 0x29` need exception or system support,
  in tens of functions each.

## A second corpus: the llvm-mingw runtime

`libc++.dll`, `libomp.dll`, `libunwind.dll` and `libwinpthread-1.dll` (PROVEN, the same script): 1494 refused linearly, 1307
reachable, in 587 functions. Ranked by functions: `lock inc m32` 195 in 159, `pause` 93 in 79 (trivial: a hint, yield or nothing),
`div r32` 169 in 67, `lock dec m32` 78 in 59, `mul r64` 127 in 55, `div r64` 105 in 41, `bsr r64, r64` 56 in 41, `lock or m32, imm`
46 in 27, `div m32` 31 in 24, `bt r32, r32` 32 in 22, `idiv r32` 44 in 21, `imul r64` 25 in 18; and `xbegin` 22 in 9 in libomp
(RTM: reached only when cpuid reports RTM, which it does not; INFERRED from libomp's lock selection, its source not read here).
So the runtime adds `pause` and weighs the `lock` forms and division more than Notepad++ does.

## What is translated now

Groups 1 to 3 of the ranked list, each a failing oracle family first and then the translation:

| Group | Test commit | Feature commit | translator_version |
|---|---|---|---|
| 1. one-operand `mul`, `imul`, `div`, `idiv` (8 to 64 bits, register and memory), and `int 0x29` | `ec67e48d` | `08c26988` | 24 |
| 2. `bt`, `bts`, `btr`, `btc` (16 to 64 bits, register and imm8 index, register and memory, `lock`) | `184ecb58` | `04308ea0` | 25 |
| 3. `lock add`, `sub`, `and`, `or`, `xor`, `inc`, `dec`, `not`, `neg` on memory (8 to 64 bits) | `963f3bc6` | `109718bd` | 26 |
| 4. `rol`, `ror`, `rcl`, `rcr` (imm8, by one, by CL), `shl`, `shr`, `sar` by CL at 8 and 16 bits, `adc` and `sbb` at 8 and 16 bits, `lock adc` and `lock sbb`; locked forms across 16 bytes | `dae2ae04` | `ccc465b6` | 27 |
| 5. `bsf`, `bsr` (16 to 64 bits), `pause`, `stos` and `movs` with and without `rep` (8 to 64 bits), `cld`, `std`, `pushfq`, `popfq` | `be071618` | `99e74534` | 28 |
| 6. `lahf`, `sahf` | `a6bb1ca4` | `0d181697` | 41 |
| 7. `prefetchw` and the other `0F 0D` hints on memory | `e208634b` | `c0a943a3` | 41 |
| 8. `cmpxchg16b`, with and without `lock` | `14df4436` | `96a1f95e` | 41 |
| 9. `cmpxchg8b`, with and without `lock` | `94494cc2` | `ac358834` | 42 |

How each works. The results are PROVEN by the oracle families and fault cases below; how the code gets them is INFERRED from reading
it, and claims about the ISA are marked:

- **Multiply:** `mul` and `imul` with one operand write AX (8 bits), DX:AX, EDX:EAX (both zero-extended) or RDX:RAX, reading the
  source first, as it may be RAX, RDX or AH. CF and OF are set when the high half is not zero (`mul`) or not the sign of the low half
  (`imul`); SF, ZF, AF and PF are undefined and not compared.
- **Divide:** inline when the dividend fits the host's divide (RDX zero for `div`, the sign of RAX for `idiv`, at 64 bits; always at
  8 to 32 bits, in a 64- or 32-bit register) and the divisor is neither 0 nor, for 64-bit `idiv`, -1; the quotient is checked to fit
  the width. Anything else leaves with `ExitReason::cpuid` at the instruction, and the runtime divides in 128 bits (`divide.cpp`) or
  stops with `ExitReason::fault`, rip at the `div`, nothing changed, and `FaultKind::divide_by_zero` or `FaultKind::divide_overflow`:
  x86 raises #DE for both and Windows has a code for each. Translated code never computes a
  quotient Arm's `udiv` or `sdiv` would give for a #DE input (0 for a zero divisor, the minimum for minimum by -1), and the host never
  traps (PROVEN by the fault cases). The flags are undefined and left as they were, and div and idiv count as readers of every flag
  in the translator's liveness pass (`76348c4c`), so a #DE shows those of the instruction before even when a later instruction of the
  block redefines them. Until `76348c4c` it did not: in `cmp rax, rbx; div rcx; cmp rax, rax` the first cmp's flags were never
  computed and the #DE showed the input flags, 0x51 instead of 0x95 (PROVEN by the fault case added in `a00e4e8c`, which failed
  in process in both orderings and in the vCPU before the fix).
- **`int 0x29`** (`__fastfail`) stops with `FaultKind::fast_fail`, rip at the `int`, the code in ECX. Other `int` vectors stay
  refused. `int3` (`ExitReason::breakpoint`), `ud2` (`FaultKind::invalid_opcode`) and `hlt` (`FaultKind::privileged_instruction`) were
  already translated; the fault cases check all three.
- **Bit test:** CF is the bit, set alone (`rmif`), so ZF stays: the SDM leaves ZF unaffected, and the EPYC 7763 does too (PROVEN, the
  bit test family compares ZF with random input flags). OF, SF, AF and PF are undefined. On a register both index forms are taken
  modulo the width. On memory an imm8 index is too, and a register index is signed and addresses a bit string: the byte at the
  operand's address plus the index shifted right by 3 (arithmetic), bit index modulo 8. That byte holds the same bit as the word x86
  reads (INFERRED: the bit string is little-endian); `lock` makes it an LSE byte atomic (`ldsetalb`, `ldclralb`, `ldeoralb`). The
  results with indices far beyond the operand and negative, at every width, are PROVEN by the bit test family, but only in the vCPU:
  in process an address wrong in bits 56 to 63 alone still reaches the right byte, as macOS runs user code with top-byte ignore, and
  the test is blind to it (PROVEN: with the `asr` of the bit-string address made an `lsr`, `translate_x86_semantics` passes all 1200
  bit test cases, while `hvf_integer` fails 163 cases, for example #12488 `bt word ptr [r15 + rax], r9w` with a data abort at
  FAR_EL1 0x2000004000410027; since `c0f2e45b` a guest exception fails its case, with its text, and the run goes on).
- **Locked RMW:** one LSE atomic with acquire and release, as `xadd` and `cmpxchg` already were (`ldaddal`, `ldclral` with the
  complement for `and`, `ldsetal`, `ldeoral`, `ldeoral` with all ones for `not`), then the flags from the old value and the operand
  as without `lock`; `neg` is a `casal` loop. `inc` and `dec` keep CF (PROVEN). TSO is kept as it is for `xadd`, the atomics having
  acquire and release semantics (INFERRED from the Arm ARM; no litmus test runs on the new forms).

- **Rotates:** CF and OF only (OF as for a count of 1, which alone defines it); SF, ZF, AF and PF stay. A masked count of 0 changes
  nothing; `rol` and `ror` at 8 and 16 bits set CF even when the count is a multiple of the width (PROVEN, the rotate family). 8- and
  16-bit values are replicated across 32 bits and rotated with `rorv` or `extr`; `rcl` and `rcr` shift the value and CF in a 64-bit
  register, by the masked count modulo 9 and 17 at 8 and 16 bits (INFERRED from the code; the results PROVEN). A 32-bit register
  rotated by 0 still has its upper half cleared, as the shifts do, and as Rosetta and the EPYC 9V45 do (PROVEN).
- **Narrow shifts by CL:** CL modulo 32 may pass the width; the value shifts in a 64-bit register. Silicon defines CF for `sar` past
  the width (the sign) and the tests compare it; for `shl` and `shr` past the width CF is undefined (PROVEN agreement on the sar
  cases, the SDM for the rest).
- **Narrow `adc` and `sbb`:** computed in 32 bits with the carry, CF bit 8 or 16 of the result, OF from the signs. `lock adc` and
  `lock sbb` are a `casal` loop with NZCV kept across it.
- **Split locks:** an LSE atomic whose operand crosses a 16-byte boundary raises an alignment fault on the M5 (PROVEN: SIGBUS in
  process for `ldaddal` at offsets 13 to 15 of 16 for 4 bytes, 9 to 15 for 8, 15 for 2; inside 16 bytes unaligned ones work). Before
  `ccc465b6` such a `lock` operand crashed the in-process test (SIGBUS, exit 138) and stopped the vCPU test with an alignment data
  abort (ESR_EL1 0x92000021). Every locked form (`xchg`, `cmpxchg`, `xadd` and the locked RMW) checks, without touching NZCV,
  whether its operand crosses 16 bytes. From `ccc465b6` it then took a plain load and store between full barriers, which lost
  updates against another vCPU (PROVEN, `18857e74`: two vCPUs doing 20000 `lock inc dword` each at offset 14 lost 7952 of 40000, and
  every width and `xadd` and `cmpxchg` lost some; the `xchg` spinlock hung). Since `021689ab` it leaves to the runtime at the
  instruction (`ExitReason::cpuid`), which runs it (`locked.cpp`, flags as x86) while every other vCPU of the VM is stopped
  (`Vcpu::exclusive`: `hv_vcpus_exit` on each vCPU in the guest, and a gate in `Vcpu::enter` that keeps them out until it is done).
  Until `e7efd455` the runtime took `cmpxchg` and `xadd` there only with `lock`, though translated code sends it the forms without
  too: those stopped the program as unsupported (PROVEN by the 66 cases of the cmpxchg8b family that `94494cc2` added for them).
  `hvf_locked` then loses no update at 2, 4 and 8 bytes, for `xadd`, a `cmpxchg` increment loop, an `xchg` spinlock, and an aligned
  8-byte `lock add` on bytes 8 to 15 from one vCPU against a split 4-byte `lock inc` on bytes 14 to 17 from the other (PROVEN). In
  process the runtime runs its first thread alone and cannot add others without a runner (runtime.h), so the runtime runs the
  instruction with nothing to stop (INFERRED from that restriction; nothing in process can run two guest threads to test it). Host
  code of other vCPUs (the runtime's own accesses for xsave or a division) is not stopped, which x86 does not order with a
  split lock either (INFERRED). Cost (measured once, rough: two vCPUs contending, setup included): 2.7 to 6.8 us per split operation
  against 0.02 us for the plain fallback before. The unaligned locked family checks both kinds, 64-byte aligned buffer, in process and
  in a vCPU (PROVEN). Exposed to the alignment fault
  before `ccc465b6`, and covered since: `xchg` with memory, `lock cmpxchg`, `lock xadd`, `lock add`, `sub`, `and`, `or`, `xor`,
  `inc`, `dec`, `not` and `neg` (`neg`'s `casal` loop) at 2, 4 and 8 bytes. Never exposed: the 1-byte forms, and every bit test, whose
  memory forms access one byte. Plain loads and stores are not exposed either (LDAPR and STLR take an out-of-line path when
  unaligned, plain ones fault on no alignment).

- **Bit scan:** a zero source sets ZF and leaves the destination whole, a 32-bit one's upper half included: the EPYC 9V45 does that,
  as Rosetta does (PROVEN, the bit scan family compares the whole register, zero sources among the cases). Else ZF clear and the
  index; CF, OF, SF, AF and PF undefined (156 cases differ there between the two, not compared).
- **`pause`** is `yield`.
- **DF** is now `CpuState::direction`, 0 at the start as Windows starts a thread. `cld` and `std` store it, `pushfq` builds RFLAGS
  from the lazy flags, DF and bits 1 and 9 (IF), `popfq` sets the six status flags and DF. Since `a3d7075a` AC (bit 18) and ID (bit 21) are kept
  in `CpuState::rflags_system` and come back through `pushfq`, as the CPUID-availability test needs (PROVEN by the rflags family,
  which toggles each on the EPYC 7763 and Rosetta; before the fix all 24 cases failed, RBX without the bit). AC changes nothing for
  Windows user code, which runs without CR0.AM (INFERRED). TF set by `popfq` is ignored: x86 raises a single-step exception after the
  next instruction, the translator does not (NOT done, by decision). IF and the other system bits are not kept. Before this `cld`, `std`, `pushfq` and
  `popfq` were refused (not translated at all). `pushfq` and `popfq` agree with Rosetta and the EPYC in every case of the strings
  family (PROVEN, RAX holds what `pushfq` stored). The 16-bit `pushf` and `popf` (66) stay refused.
- **`rep stos` and `rep movs`:** one element per pass, forward or backward by DF, RDI, RSI and RCX updated after each, RCX 0 doing
  nothing. A fault part way leaves them as x86 does (PROVEN in a vCPU, `hvf_string_fault`, a new test target: `rep stosb` with RCX
  100 five bytes before an unmapped page faults with RCX 95 and RDI at the page end, the five bytes written; also `rep stosq`, a
  `rep movsb` whose source faults, backward `rep stosw` and `rep movsd`, and RCX 0 on an unmapped address, which returns). Overlapping
  `movs` forward and backward agree with silicon (PROVEN, strings family). The elements are plain accesses between barriers, as a
  fast string operation allows (INFERRED from the SDM's ordering rules; no litmus test). A long `rep` cannot be stopped part way by
  the runtime (NOT handled). Address-size (67) and segment-override forms and `repne` stay refused.

Groups 6 to 8 agree with Rosetta and with an x86 CPU (see Tests), and cpuid reports them: CMPXCHG16B in leaf 1 ECX bit 13, LAHF and
PREFETCHW in leaf 0x80000001 ECX bits 0 and 8 (`467fd870`, `a7f15c88`, `1102c13e`). "The EPYC" below is that CPU, an AMD EPYC 9V45.

- **`lahf` and `sahf`:** AH is SF, ZF, 0, AF, 0, PF, 1, CF. `lahf` builds it from the lazy flags with the code `pushfq` uses.
  `sahf` puts SF, ZF and CF into NZCV with two `rmif`, which leave V alone, and AF and PF into their sources as `popfq` does. In
  the liveness pass `lahf` reads every flag but OF, and `sahf` defines every flag but OF, so an OF from before stays wanted across
  it. PROVEN against Rosetta and the EPYC: every AH through `sahf`, alone and with a `lahf` after, and both after `add`, `sub`,
  `cmp`, `adc`, `sbb`, `inc`, `dec` and `neg` at each width. AF after a logical instruction or a shift is undefined, so no case
  has `lahf` store it.
- **`0F 0D` on memory** is a hint and becomes no code at all: the address is not computed, so none can fault. PROVEN against
  Rosetta and the EPYC for /0 (`prefetch`), /1 (`prefetchw`) and /2 (`prefetchwt1`) at null, unmapped and non-canonical addresses.
  /3 to /7 are reserved aliases by AMD's manual and are taken the same way: the EPYC runs them all at an unmapped and at a
  non-canonical address (PROVEN, a probe in the same run). Rosetta raises SIGILL for them and LLVM does not decode them (PROVEN,
  both), so only the decoder test holds them. With a register operand `0F 0D` stays refused; the EPYC raises #UD for /1 (PROVEN).
  Whether a `prfm` would gain anything was not measured (NOT verified). The SSE hints of `0F 18` are refused as before.
- **`cmpxchg16b`** is one `caspal`, which has acquire and release semantics as the `casal` of `cmpxchg` has. It takes pairs of an
  even register and the next; the scratch registers hold two, x10:x11 for RDX:RAX and the old value and x16:x17 for RCX:RBX, so an
  address computed in x16 moves to x12. RAX and RDX are written after it, so a fault in it leaves them whole (INFERRED from the
  code). ZF alone changes: `clz` of the difference has bit 6 set only for zero, and `rmif` moves that bit into Z. PROVEN against
  Rosetta and the EPYC: equal, one half, both or one bit different, the halves swapped, the address in RAX, RBX, RCX, RDX or RSP,
  flags from before kept.
- **Its #GP:** an address that is not a multiple of 16 stops with `FaultKind::general_protection`, rip at the instruction, every
  register, flag and byte as before (PROVEN by seven fault cases). It counts as a reader of every flag, as `div` does. The EPYC
  raises #GP (trap 13) at each of the 15 offsets, with and without `lock`, rip at the instruction and RAX, RBX, RCX and RDX as
  before (PROVEN, the same probe). Rosetta does not: without `lock` it runs the instruction, with it it raises SIGBUS (PROVEN at
  offsets 1, 4, 8 and 15, another program that is not in this repository).
- **Between vCPUs** (`hvf_locked`, PROVEN): a million additions to both halves lose none against the same from the other vCPU, with a
  RIP-relative operand, nor against `lock add` on the low half, on the high half or across both; nor against 20000 split `lock add`
  at offset 12, which stop the other vCPU. A plain `add` on the high half loses some. As a fence between a
  store and a load of another word, it lets no load come first, whether or not the exchange stores, for an integer and a vector store,
  with hardware TSO and with LDAPR/STLR on vCPUs without it; with nothing in between, loads do come first in all four.
- **A gap in that fence without hardware TSO** (INFERRED from the code and the memory model; the M5 never showed it): an exchange that
  does not store is a load with acquire and no release, so an earlier plain store may come after it and after a later load, which x86
  forbids. An exchange that stores is a full barrier. With LDAPR/STLR an aligned integer store is an STLR and stays ordered; vector
  stores, misaligned integer stores, `stos` and `movs` are plain ones after a barrier and do not. With barriers every store is plain, so
  every one is exposed, and no test runs two vCPUs in that mode. `cmpxchg` and its `casal` have the same gap. A `dmb ish` before the
  exchange would close it. The guest runs with hardware TSO, where the gap does not exist.
- **`cmpxchg8b`** (the same opcode without REX.W) is one 64-bit `casal` of EDX:EAX with ECX:EBX, and ZF comes from the comparison as
  above. It takes any address: across a 16-byte boundary it leaves to the runtime, as the split locks do. When the values are equal
  all of RAX and RDX stays; else EAX and EDX take the old value, zero-extended. PROVEN against Rosetta and an AMD EPYC 7763 (run
  51537285411), which agree in all 304 cases: the values of the `cmpxchg16b` family, addresses that are a multiple of 8, others
  inside 16 bytes and across a boundary, the address in RAX, RCX, RDX and RBX, random upper halves in those registers. Before group 9
  cpuid reported CX8 (leaf 1 EDX bit 8, part of the baseline) without it. Between two vCPUs an increment loop loses none of 2000000
  updates, nor of 40000 at offset 12. With the `casal` replaced by a load, a comparison and a store (a mutation, not committed) the
  oracle still passes and the first loop loses 892020 (PROVEN). The gap in the fence above is this one's too.

### Tests

The integer oracle (`x86_semantics.py`) now has families and the AVX checker's fingerprint scheme (`x86_semantics_check.h`,
`b5d35e99`): `testdata/x86_silicon.txt` has a `corpus` line per family run on x86 silicon and the overrides in the AVX file's format,
written by `docs/macos/integer-data/silicon_overrides.py`. Since `23c82360` the `generated` hash also covers each case's defined
flags and inputs (marking a flag defined makes the tests refuse the file until the family runs on silicon again: PROVEN by marking
CF defined in the bit scan family, which the test then refused), and each line has `differently=N`, the cases the runner encoded
otherwise and so did not compare, which must be 0 unless the line says `explained`; it is 0 for every family. A family without a silicon run fails. The old override (registers only)
became a case line of the `random` family. The directed families set their registers per case, edge values first (0, 1, 2, -1, the
signed minimum and maximum and their neighbours, powers of two), with random input flags, and compare only the flags x86 defines
after the case (all of them where an instruction must leave a flag alone). Every case runs in process with LDAPR/STLR and with
barriers (`translate_x86_semantics`) and in a vCPU with hardware TSO (`hvf_integer`, a new test target), with these results
(PROVEN, the three test runs at the end of this work):

| Family | Cases | Failures in process (each ordering) | Failures in a vCPU |
|---|---|---|---|
| random (the existing sequences) | 10000 | 0 | 0 |
| multiply | 1120 | 0 | 0 |
| divide (no #DE inputs: Python leaves them out) | 1303 | 0 | 0 |
| bit test | 1200 | 0 | 0 |
| locked | 864 | 0 | 0 |
| rotate | 1041 | 0 | 0 |
| shift by cl | 312 | 0 | 0 |
| carry narrow (with lock adc, lock sbb) | 464 | 0 | 0 |
| flag readers (setc, seto, cmovc, jc in the same block after bt, mul, a rotate, a narrow shift or adc) | 144 | 0 | 0 |
| unaligned locked (inside 16 bytes and across) | 496 | 0 | 0 |
| bit scan | 156 | 0 | 0 |
| strings (stos, movs, cld, std, pushfq, popfq, pause) | 272 | 0 | 0 |
| rflags (AC and ID through popfq and pushfq) | 24 | 0 | 0 |
| shift by one (narrow shl, shr, sar by 1, every top-bit and carry combination) | 144 | 0 | 0 |
| lahf and sahf | 912 | 0 | 0 |
| prefetch (0F 0D /0 to /2) | 51 | 0 | 0 |
| cmpxchg16b | 304 | 0 | 0 |
| cmpxchg8b (304), and cmpxchg and xadd without lock across 16 bytes (66) | 370 | 0 | 0 |
| fault cases: #DE from `div` and `idiv` at each width, by zero and by overflow, a memory divisor, a #DE after a `cmp`, `int 0x29`, `int3`, `ud2`, `hlt`; #GP from `cmpxchg16b` (7), `xgetbv`, `xsave` and `xrstor` | 34 | 0 | 0 |

`cmpxchg16b` at `fs:` and `gs:` addresses, one of them with a 32-bit base, is in `translate_runtime`, and so is `cmpxchg8b` across
16 bytes at those and at a RIP-relative one. The oracle starts its buffer on 64 bytes for `cmpxchg16b`, which would raise #GP
elsewhere on silicon, and for the `cmpxchg8b` family, whose operands are to cross 16 bytes there too. It starts 8 bytes past 16 for
the others, as in the runs their lines came from: `strings` leaves an undefined AF that shows where the buffer is.

Before each feature commit the family failed whole: every case "did not return (exit 6)", the unsupported exit, and 21 of the 23
fault cases (all but `int3` and `ud2`) took the unsupported exit instead of the fault.

The controls below must go wrong, which takes two vCPUs that overlap: on a busy machine one can end before the other starts, and the
test then failed. Since `1b74c9f4` all rows run again, for 8 rounds at most, until every control goes wrong in the same round. A row
that must hold fails the test in whichever round it fails.

Atomicity (`hvf_locked`, a new test target, PROVEN in three runs): two vCPUs run a million iterations each of `lock inc`, `lock dec`,
`lock add` (imm8), `lock sub` (register) and `lock xadd` on one 32-bit word, and none loses an update. The control, a plain `inc` on
the same word, loses about half (996602 and 992116 of 2000000 in two runs), so the vCPUs did overlap. Since `6984a54b`:

- `lock neg` and `lock not` run 16 trials of 200000 each per vCPU on a word of 5, and every trial ends at 5. A lost negation or
  complement shows in a trial with odds of a half (an even number cancels), so a translation that loses them passes with odds near
  2^-16 (INFERRED from that model).
- `lock or` with `lock and`, `lock xor` twice, `lock bts` with `lock btr` and `lock btc` twice work on one word, a bit per vCPU:
  each sets its bit, checks it is set, clears it and checks it is clear, an `xchg` (a full barrier) before each check so that the
  check reads the word and not the vCPU's own store. No check of 4000000 fails. The control, plain `or` and `and`, fails 374 and 589
  in two runs. With `lock or` translated as a plain load, or and store (a mutation, not committed), 6130 checks of `lock or` fail
  (PROVEN). Without the barrier the control failed none: a vCPU's load is served from its own store first.
- `lock adc` and `lock sbb` of 0 with CF set (by `cmp eax, 2` with EAX 1) count up and down on two vCPUs since `2e22e846`, with no
  update lost. With their `casal` replaced by a plain store (a mutation, not committed) they lose 994964 and 897969 of 2000000, while
  the `hvf_locked` before `2e22e846` passed with that mutation (PROVEN).
- The narrow shifts' OF: with the CF xor dropped from the narrow shift by CL (a mutation), the shift by cl family fails 2 of 312
  cases and the shift by one family, added in `59ce9970`, 16 of 144 (PROVEN).

### x86 silicon against Rosetta

Every case ran on Rosetta (the build) and on GitHub's x86-64 runners through `raven-macos-bench`'s `integer-oracle` workflow, which
generates the cases there, assembles them with clang as the build does and runs the oracle twice (the two runs were identical every
time). The runs: AMD EPYC 9V74 (runs 44522174773 and 44522713416), AMD EPYC 7763 (44523646082 and 44524257886, the last holding every
family then, dump sha256 `8b28a4ea...`), AMD EPYC 9V45 (44526496471, with group 4, dump sha256 `c4477a00...`). PROVEN by
`silicon_overrides.py` on the dumps; group 5 on an AMD EPYC 9V45 too (44527495718, dump sha256 `11298321...`):

- **multiply, divide, bit test, locked:** silicon and Rosetta agree in every register, every memory byte and every defined flag. They
  differ only in flags x86 leaves undefined: 1039 multiply cases and 1231 divide cases (bit test and locked none), not compared.
- **rotate, shift by cl, carry narrow, flag readers, unaligned locked:** the same: no difference in a compared result; undefined flags
  differ in 7, 278, 0 and 38 cases of the first four. In 29 of unaligned locked it is the flags after a `cmpxchg`, which Rosetta gets
  wrong (see cmpxchg8b below) and these cases do not compare, ZF apart.
- **rflags, shift by one:** the same on the EPYC 7763 (run 44532999818): ID and AC toggle on both; undefined flags differ in 0 and
  144 cases.
- These counts come from the dumps, which are artifacts of the bench runs and not in this repository; the summary of the last
  (`silicon_overrides.py` on the build's Rosetta dump and the EPYC 7763 dump of run 51537285411, sha256
  `1005ecb70f861499837ec938c638257f33399408a2f78450fab52fb6e074a559`, holding every family) is
  `docs/macos/integer-data/silicon_summary.txt`.
- **Case counts:** the silicon runs count the oracle's cases only (17372 at group 5, 17540 before group 6, 18807
  before group 9, 19177 now); the vCPU test adds the fault cases, 23 before `cmpxchg16b`, 30 with it and 34 now, which never run on
  x86 (a #DE would kill the oracle), hence its 17395, 17563, 18837 and 19211.
- **random:** the one known difference stays, the RAX a 32-bit `lock cmpxchg` leaves (case 8316), now held to the EPYC; 2609 cases
  differ only in flags they do not compare, undefined ones or those after a `cmpxchg`.
- **lahf and sahf, prefetch, cmpxchg16b:** the same on an AMD EPYC 9V45 (run 51472040008, every family), undefined flags included. The
  run also executed what the oracle cannot hold, `cmpxchg16b`'s #GP and the hints /3 to /7, in a probe that is not in this repository.

- **cmpxchg8b:** no difference in the 304 cases on an AMD EPYC 7763 (run 51537285411, every family), nor in the 22 of `xadd` across
  16 bytes. In 28 of the 44 of `cmpxchg` Rosetta is wrong, and they are held to the EPYC: the 22 that do not store have the flags of
  memory minus accumulator, not of accumulator minus memory, and the 6 of 32 bits that store lose the upper half of RAX.
- **Rosetta's `cmpxchg` elsewhere** is wrong in the same two ways, with `lock` or without, at every size and every offset in 64 bytes.
  PROVEN on macOS 27.2.1 by a probe that is not in this repository: of 102287 that do not store and whose flags depend on the order of
  the subtraction, all have the wrong ones, and all 25600 of 32 bits that store clear the upper half. The other families therefore
  compare only ZF after a `cmpxchg`. The probe found a third error, which no case here meets: `lock cmpxchg` on 16 bits across a
  16-byte boundary, with the values equal, sets ZF and stores nothing when any of bits 16 to 31 of RAX is set.

No other silicon-against-Rosetta difference in a result x86 defines was found in groups 1 to 9.

### Reachable refused instructions, before and after

PROVEN (`integer_reach.py` on the same images, rerun after each feature commit):

| Corpus | Before (`fd54dc53`) | After group 1 | After group 2 | After group 3 | After group 4 | After group 5 |
|---|---|---|---|---|---|---|
| notepad++.exe | 3675 | 2454 | 755 | 638 | 169 | 34 |
| GUP.exe | 858 | 686 | 305 | 238 | 68 | 15 |
| NppConverter.dll | 203 | 165 | 73 | 41 | 16 | 1 |
| nppPluginList.dll | 69 | 60 | 41 | 21 | 6 | 0 |
| mimeTools.dll | 79 | 62 | 43 | 23 | 7 | 0 |
| NppExport.dll | 124 | 98 | 55 | 35 | 18 | 3 |
| **Notepad++, GUP and plugins** | **5008 in 1772 functions** | **3525 in 1131** | **1272 in 428** | **996 in 284** | **284 in 169** | **53 in 21** |
| libc++.dll | 474 | 311 | 276 | 136 | 99 | 24 |
| libomp.dll | 730 | 342 | 309 | 147 | 135 | 42 |
| libunwind.dll | 8 | 4 | 3 | 3 | 3 | 1 |
| libwinpthread-1.dll | 95 | 78 | 74 | 1 | 1 | 1 |
| **runtime DLLs** | **1307 in 587 functions** | **735 in 423** | **662 in 379** | **287 in 178** | **238 in 165** | **68 in 32** |

Linearly, Notepad++, GUP and the plugins now have 1291 refusals (7910 before), the runtime DLLs 68 (1494 before). What is left after group 5, the whole list (PROVEN, the script):

- Notepad++, GUP and the plugins, 53 instructions in 21 functions: `shrd r64, r64, cl` 10 in 4, `bswap r32` 6 in 4, `bswap r64` 6
  in 3, `prefetchw m8` 3 in 3, `insb` 3 in 2, `vpminuq` (AVX-512, four forms) 12 in 2, `cmpsb` 2 in 2, and one each of `insd`,
  `in r32, r16`, `out imm, r32`, `cli`, `or r8, imm`, `lahf`, `sahf`, `cmc`, `retf`, `mov m16, es` and `sfence`.
- The runtime DLLs, 68 in 32: `xbegin` 22 in 9, `xabort` 5 in 5 and `xend` 5 in 5 (RTM, never reached while cpuid reports no RTM:
  INFERRED), `tpause` 6 in 6, `shrd r64, r64, cl` 11 in 3, `shrd r32, r32, cl` 10 in 3, `jecxz` 2 in 1, and one each of `bswap r32`,
  `shld r64, r64, cl`, `shld r64, r64, imm`, `shrd r64, r64, imm`, `umonitor`, `umwait` and `mfence`.

Of these, `prefetchw`, `lahf` and `sahf` are translated since (groups 6 and 7); the script was not rerun (NOT verified).

## Open items

- **The failed exchange as a fence** without hardware TSO, `cmpxchg` included (above).
- DF is not in the context an exception would report, nor restored by anything but `popfq` and `cld` (NOT done).
- A split lock costs microseconds and stops every vCPU; code that takes many would be slow (not measured on real software).
- A #DE or an `int 0x29` is a fault exit; delivering it to the guest as an exception is the runtime's caller's work (NOT done here).
- **Precise exception state (design item).** A #DE now shows the flags before the div, but a faulting memory access does not:
  liveness does not count a load or store as a flag reader, so flags an earlier instruction defined and a later one redefines may
  never be computed when the access faults. That predates this work and is not fixed by making every access a reader (too costly);
  it belongs with a side table from host pc to guest state, which would also give the guest rip and the flags at a fault.
- The runtime's division reads a memory divisor through `GuestMemory::read`, as xsave does. An unmapped
  divisor faults in translated code first, since `divide` reads its source before any exit (the review confirmed it). But
  `Vm::read` throws on an operand that straddles two mappings, so a divisor across a mapping boundary that reaches the runtime's
  re-read in `divide.cpp` is a host error, not a guest fault (NOT handled).
- The division slow path costs an exit to the runtime (a dividend wider than 64 bits, as in 128-bit arithmetic, and every 64-bit
  `idiv` by -1): its cost was not measured.

- The walk does not follow indirect calls: functions reached only through vtables or callbacks outside `.pdata` are missing, and a
  reachable count with them would be higher (NOT measured).
- Whether each group is on a path a user action runs was not measured: reachable here is static.
- The linear count's 2300 unreachable refusals in Notepad++ were not split into data, padding and indirectly reached code.
