# CPU mediation: mechanisms, alternatives and measured cost

Study for replay R4.4, 23 December 2026. It records what each mediated
instruction class needs, which mechanisms could provide it, what they
cost, and what was measured. It recommends an order of work but commits
to no architecture: VMX/SVM is neither chosen nor ruled out.

Code referred to: `guard_mechanism` in `guest/runtime.c` (which mechanism
a page gets), `machine_probe_classes` in `guest/kernel_platform.inc`
(which classes this machine needs scanned), the [CPU modes](native-replay.md#cpu-modes).
Tools: `tools/mediation_survey.py` (where an image's starts are, and
what they are) and `tools/bench_mediation.py` (time per workload and
mode, stepped-instruction counts and the busiest stepped pages).

## The principle

Recording observes a run. It must not change what the program sees.
Before this study, recording an overflow image switched it from
unmediated to stepped, so a recorded run saw the virtual profile and an
unrecorded run saw the CPU's own. That is fixed by the CPU modes:

- `virtual` (default) and `exact` present the same profile; recording
  always uses `exact`.
- `native` exposes the CPU and is never recorded.
- No threshold changes the mode. A guarantee asked for is honoured or
  refused.

What is left is a cost question: how cheaply each mode can be honoured.

## Classes are independent

Each class of instruction that reads the machine can be mediated by its
own mechanism. Nothing requires one mechanism for all of them, and
nothing requires that a mechanism exact recording needs be used for
ordinary execution.

| Class | What varies | Cheapest reliable mechanism | Fallback | Where it can be left to the CPU |
| --- | --- | --- | --- | --- |
| `cpuid` | Everything the profile masks | CPUID faulting (R4.3): no scan, no stepping, one #GP per execution | Debug registers (virtual mode only: an RF or SS escape gets the CPU's answer); stepping | Nowhere: every CPU executes it |
| `xgetbv` | Index 1 (XINUSE) only; index 0 is the contract's XCR0 | Debug registers or stepping | — | Where XGETBV1 is absent: index 1 #GPs (boot probe) |
| `rdrand`, `rdseed` | Random | Debug registers or stepping. No ring-3 trap exists without virtualisation (VMX has RDRAND and RDSEED exiting) | — | Where the CPU #UDs on them (boot probe) |
| `rdpid` | IA32_TSC_AUX, which the kernel sets | Debug registers or stepping, today | Candidate: hold TSC_AUX at a constant on every core, then leave `rdpid` to the CPU (not done: the profile hides it, so this is a policy change) | Where it #UDs (boot probe) |
| `xbegin` | Transaction outcome | Debug registers or stepping | Candidate: Intel's TSX_CTRL (RTM_DISABLE) makes every transaction abort at once, deterministically, where the MSR exists | Where it #UDs, and under TCG, which runs C7 F8 as `mov` (boot probe) |

Classes are now chosen from what the machine does, not what CPUID says
([scan classes from boot probes](native-replay.md#scan-classes-from-boot-probes)).
On TCG Haswell that removes `xbegin`, which was 56 of the native script
runner's 63 starts.

## Alternatives considered

### Selective translation and load-time instrumentation

Rewrite each mediated instruction at load into a call or a trapping
instruction, or instrument the image when it is admitted.

- **Limitation, fundamental.** x86 has no instruction boundaries in the
  bytes. 60 of the 63 starts in the native script runner are byte
  patterns inside other instructions, not real instructions (survey
  below). A program can jump into the middle of an instruction, so
  rewriting the real instructions leaves the hidden ones live, and
  rewriting the patterns corrupts the instructions that contain them.
  Static disassembly cannot decide which offsets are reachable.
- **Conflicts with a requirement.** It changes executable bytes, which
  this work keeps unchanged (R4.4), and it makes the bytes that run
  differ from the bytes the receipt names.
- **Where it could still fit.** A compiler that emits no mediated
  instruction and no hidden pattern (Lub's back end can guarantee the
  first and check the second) needs no translation at all: such images
  are clean. That is a toolchain property, not a runtime mechanism.
- Cost: large (a decoder-rewriter with relocation), and not reliable.
  Not pursued.

### Hardware-assisted faulting

Use what the CPU offers to make an instruction fault in ring 3.

- CPUID faulting: built (R4.3). KVM emulates it for any guest vendor, so
  it is available on Earnest's AMD host under KVM; bare metal AMD
  offers it on recent families (HWCR bit 35), and Intel since Ivy Bridge.
- CR4.TSD, UMIP, PCE, FSGSBASE, PKE, EFER.SCE: built (L7, R0).
- TSX_CTRL for `xbegin`: available on some Intel parts only; AMD has no
  RTM at all.
- No ring-3 fault exists for `rdrand`, `rdseed` or `xgetbv(1)`.
- Cost: small per class, zero per instruction where it removes a class
  from the scan.

### Debug registers (the guard)

Four execution breakpoints. Cheap (one #DB per execution), but limited
to four addresses and conditional: a program can suppress a breakpoint
with RF after `iretq`, and the architecture allows one to be lost after
a load of SS. Used now only in virtual mode, for whole pages, fewest
starts first.

A **candidate hybrid for exact mode**, not built: debug registers are
exact if the program cannot reach an escape unmediated. The escapes need
an `iretq` (byte CF, with or without REX.W) or a load of SS (8E /2;
`pop ss` is invalid in 64-bit mode). If every page holding one of those
byte patterns at any offset is stepped, and the kernel itself never
returns to a start with RF set (a fault taken on the start's own fetch
would set it, so the kernel must clear RF when it resumes at a start),
then a breakpoint on a start cannot be suppressed. That would let exact
mode use the debug registers on up to four hot starts. It needs its own
review and fault-injection tests before it can claim exactness. How
common CF and 8E bytes are in real images decides whether it helps; the
survey tool can count them.

### Page stepping

Built (R4.4). Exact, any number of starts, no byte changes. One trap per
instruction executed on a marked page, and one thread at a time per
stepped sandbox. Its cost is proportional to how hot the marked pages
are, not to how many starts there are.

### VMX/SVM

Run each sandbox as a guest of Eidolon's own hypervisor.

- Gains: `cpuid` exits unconditionally on both. VMX also has RDRAND,
  RDSEED and (with XSAVES controls) related exits, so `rdrand` and
  `rdseed` could be mediated with no scan. As far as checked here,
  SVM's intercept list has no RDRAND or RDSEED intercept; confirm
  against the AMD APM, volume 2, chapter 15, before relying on either
  answer.
- Costs: a large implementation (two vendor paths, VMCS/VMCB, EPT/NPT,
  interrupt and exception reflection, nested state for every core). On
  Earnest's machine Eidolon itself runs under KVM, so it needs nested
  virtualisation, whose exits are much more expensive than ordinary
  ones. Not measured.
- It does not remove the scan on AMD for `rdrand` if SVM lacks the
  intercept, so it would still need stepping or the guard there.

## Measurements

`python3 tools/bench_mediation.py --build-dir out --cpu Haswell --repeat 3`,
QEMU 8.2 TCG, two-core workspace, `guest-native-smp-probe`, `-cpu
Haswell` (scan classes `cpuid,rdrand,rdseed`). Median of three, wall
time from the command to `EIDOLON_LAUNCH_END`. TCG results are evidence
about TCG: stepping's relative cost under KVM is unknown until measured.

| Workload | native | virtual | exact | record | Stepped (exact) | Busiest stepped page |
| --- | --- | --- | --- | --- | --- | --- |
| Native script runner, start-up only (`startup.luau`) | 0.15 s | 0.14 s | 0.38 s | 0.54 s | 7,960 | 0x6002d000: 7,411 |
| Script runner, numeric loop (`compute.luau`) | 0.33 s | 0.37 s | 0.59 s | 0.77 s | 9,898 | 0x6002d000: 8,351 |
| Script runner, string and table work (`strings.luau`) | 0.55 s | 0.75 s | over 60 s (launch limit) | over 60 s | 2.2 million in 60 s | 0x6002d000: 2.16 million |
| Launch-call loop (`launch.elf replay-calls`) | 0.03 s | 0.03 s | 0.24 s | 0.24 s | 7,656 | 0x60001000: 7,656 |

Virtual mode steps 14 instructions in each script run: page 0x60029000
(four `cpuid` starts in a static initializer) does not fit in the four
debug registers once pages 0x6002a000 and 0x6002d000 take three.

The resident Luau colleague (`tests/check_guest_colleague.py`, a real
multi-turn conversation workload on `guest-model-resident`) passes in
the default virtual mode in 35 s for the whole test, two boots included.
In #99 it timed out when its interpreter was stepped.

**Correction.** Earlier figures in this work (12.7 s unrecorded, 25.9 s
stepped for start-up) were an artefact of the benchmark harness, which
waited out a 25-second serial timeout on every run. The figures above
are from the fixed harness.

### Under KVM (AMD Ryzen 5 5600X, 24 December 2026)

Same workloads, `--accel kvm --cpu host`: every mode took the same time
(0.06 s start-up, 0.08 s numeric, 0.12 s strings, 0.03–0.04 s launch
calls) and nothing was stepped, because CPUID faulting removes `cpuid`
from the scan and the CPU has no RTM. Recording added about 0.15 s per
script run. Recommendation 1 below is therefore answered for this host:
the main workloads are clean, and mediation costs nothing on them. Full
table in [hardware testing](hardware-testing.md#benchmark-under-kvm-24-december-2026-61c018e).

## Where the cost arises

From `tools/mediation_survey.py out/guest/native-script.elf`:

- 63 candidate starts on 25 pages: 3 real `cpuid` instructions, 4
  `cpuid` patterns inside other instructions, and 56 `xbegin` patterns
  inside other instructions.
- The hot page is 0x6002d000. Its only start is a `cpuid` *pattern*
  inside `luaV_gettable`, the interpreter's table lookup. Nothing ever
  executes a `cpuid` there, but every table lookup runs on a marked page
  in exact mode. That single false positive is the whole cost of
  `strings.luau`.
- Residual starts by machine: on TCG, 7 starts on 3 pages; with CPUID
  faulting and no RTM (KVM on Earnest's AMD host is expected to be this
  case), 0, so the script runner is clean and exact mode costs nothing;
  with faulting and RTM (an Intel host exposing TSX), 56 `xbegin`
  patterns on 22 pages, including `luaL_buffinitsize`, which was hot
  in an earlier stepped run (1.6 million steps).

So the cost is not stepping as such, nor the number of starts: it is
**false-positive marks on hot pages**, and the machine decides how many
remain.

## Recommendation, in order

1. **Run the KVM validation** (`make validate-kvm`) and this benchmark
   with `--accel kvm` on the AMD host. If CPUID faulting holds there,
   the main workloads are clean and every mode costs the same; the
   architecture question may not need answering for them.
2. **Remove classes the machine can neutralise** (cheap, no new
   mechanism): hold TSC_AUX constant for `rdpid`; use TSX_CTRL for
   `xbegin` where present.
3. **Measure the candidate exact hybrid** (debug registers made exact
   by stepping the escape patterns) with the survey tool before building
   it: it helps only if few pages hold CF or 8E bytes.
4. **Keep hidden patterns out of Lub's output.** The Lub back end can
   check that it emits no candidate pattern at any offset, so
   Lub-compiled programs are clean by construction on every machine.
5. **VMX/SVM** only if 1–3 leave a workload that matters too slow, and
   after measuring nested-virtualisation exit cost on the AMD host.
