# Testing off TCG: KVM validation and bare-metal validation

[Native replay](native-replay.md#native-validation) · [Current hardware](current-hardware.md)

Status, 24 December 2026: **KVM validation passed once, on a GitHub
runner** (AMD EPYC 7763, nested KVM, Azure kernel 7.0, QEMU 10 in Debian
trixie; workflow `kvm-validation.yml`, run on every PR and push to
main). Not yet passed on Earnest's own AMD host (runs below). Bare-metal
validation has not been run.

Results from QEMU's TCG are evidence about TCG. Eidolon needs two further
kinds of evidence. They are kept apart: neither stands in for the other,
and each report says which kind it is (`"kind": "kvm"` or
`"kind": "bare-metal"`).

| Kind | What runs Eidolon | What a pass shows | What it does not show |
| --- | --- | --- | --- |
| KVM | A KVM guest on a Linux host | The kernel's side under a real hypervisor: what it turns on, which path answers, that the paths agree, multicore under hardware timing | Anything a physical CPU does where KVM emulates it, such as CPUID faulting (KVM intercepts every guest `cpuid` and emulates the fault itself) |
| Bare metal | Eidolon booted directly by the machine's UEFI | What the CPU itself does: its faulting, breakpoint suppression (RF, a load of SS), timing | Other CPUs |

## KVM validation on the AMD machine

An Intel host is not needed. KVM emulates both kinds of CPUID faulting for
guests of any vendor (Linux, `arch/x86/kvm/msrs.c` and `cpuid.h`, read
23 December 2026):

- `MSR_PLATFORM_INFO` reads back with the CPUID-faulting bit set, and
  `MSR_MISC_FEATURES_ENABLES` accepts bit 0 whenever that bit is set,
  whatever the host's or the guest's vendor. KVM has done this since
  Linux 4.12. QEMU leaves it on; a 2019 patch to turn it off was never
  merged.
- `HWCR` bit 35 (AMD's `CpuidUserDis`) is accepted only when the guest's
  CPUID shows `GpOnUserCpuid` (Fn8000_0021 EAX bit 17), which KVM
  emulates in recent kernels and QEMU may or may not pass on.
- The fault itself is KVM's: KVM checks either bit before it emulates
  `cpuid`.

So the kernel uses the Intel kind under KVM even when the guest reports
AuthenticAMD and lacks `CpuidUserDis` (`cpuid_faulting_how` in
`guest/kernel_platform.inc`). The contract line names the kind:
`cpuid_fault_via=misc-features` or `hwcr`.

### Running it

Prerequisites on Fedora: `qemu-system-x86`, `edk2-ovmf`, `clang`, `lld`,
your user in group `kvm`, and the repository environment (`sdc -u`; the
runner needs `orjson`). Then, from the repository root:

```
make validate-kvm
```

This builds the two kernels and the fixtures into `out-kvm/`, then for each
CPU model (`host`, and `Haswell`, so a GenuineIntel guest is covered on any
host) runs `tools/check_guest_guard.py --both --require-fault --accel kvm`:

- the guard-only kernel, then the default one;
- they must give the same profile id and the same answers;
- the default kernel must report `cpuid_trap=fault`, and its `cpuid`
  launches must have been answered by the fault (`mediated-fault=` on
  `EIDOLON_LAUNCH_END`) and never by the guard.

A run where faulting is not turned on, or where only the guard answered,
fails. A pass by the guard is not a pass of R4.3.

It writes `out-kvm/validation/<UTC time>/report.json` and one log per
model. The report names the host CPU, kernel and distribution, QEMU, the
firmware and the Eidolon commit (`-dirty` if the tree had changes). Keep
passing reports as evidence under `docs/validation/kvm/`, and mark R4.3
validated in [native-replay.md](native-replay.md) only from such a report.

One model: `make check-guest-kvm-fault KVM_CPU=host`. The runner's
options: `python3 tools/kvm_validation.py --help`.

### Runs so far

| Date | Host | Commit | Result |
| --- | --- | --- | --- |
| 23 December 2026 | AMD Ryzen 5 5600X (family 25, model 33), Fedora 45, Linux 7.4, QEMU 11.1.3 | `0373f23` | **Failed before any check.** `host` and `Haswell` both booted, brought all vCPUs online and reported `cpuid_fault=1 cpuid_fault_via=misc-features cpuid_trap=fault` (KVM's faulting was turned on). Under `host`, `EIDOLON_MACHINE_SCAN scan=xgetbv,rdrand,rdseed`. Then the storage broker's first probe failed (`EIDOLON_BROKER_FRAMES_TAKE`, `_RETURN`, `EIDOLON_GUEST_SETUP_FAIL`) and no prompt came. The benchmark stopped at the same point. Cause not yet known. |

| 23 December 2026, rerun with `make diagnose-kvm` | same | `43269b6` | Every KVM boot that printed a marker failed the same way: `EIDOLON_BROKER_PROBE_FAIL version=01 vector=40` with rip at the broker's entry (`0x100200000`), so a local APIC timer interrupt was taken before the broker's first instruction. Same with the boot probes compiled out (`guest-native-smp-noprobe`), with `Haswell`, at 1, 2 and 4 vCPUs, and on the reference image; TCG reached the prompt. The faulting-off kernel (`guest-native-smp-guard`) printed no guest marker in 60 s, so CPUID faulting is not yet ruled out. |

| 24 December 2026, `make diagnose-kvm` twice | same | `aa233c4` (#102) | **Boots.** 12 of 14 KVM boots reached the prompt in 1–2 s: the default kernel at 1, 2 and 4 vCPUs under `host`, under `Haswell`, the faulting-off kernel, the no-probe kernel and the reference image, with CPUID faulting on (`cpuid_trap=fault`) and `scan=xgetbv,rdrand,rdseed`. So the stale-timer rule cleared the broker failure. Two boots, one per run and of different images (`guest-native-source` in the first, `guest-native-smp-probe` under `Haswell` in the second), printed no guest marker in 60 s, the same as the guard boot of the previous run: an intermittent hang before the kernel's first line, not yet diagnosed. Whether `EIDOLON_TIMER_STALE` was printed is not in that report; since this run the report carries those lines, the log size and, for a boot with no guest marker, the log's last text. |

| 24 December 2026, `make validate-kvm` twice and the benchmark | same | `61c018e` | **Validation failed on a test assumption.** Both runs booted and reached R4.4's concurrency check, which required the clean and stepped thread fixtures to give one answer. The clean one computes from the constant "Genu"; the stepped one from leaf 0's EBX, which under KVM is the host's vendor ("Auth"), even for `-cpu Haswell`, because QEMU keeps the host vendor under KVM. Both answers were each exactly right (`4fa7a67f 4fa7a67d` for "Auth", `59b4467b 59b44671` for "Genu"). Fixed in #103: each answer is checked against its own model. One of the four boots was a firmware stall (Haswell, first run). **The benchmark ran**: see below. |
| 24 December 2026, GitHub runner, first run | Intel Xeon Platinum 8370C (nested KVM) | #104's first commit | Booted every time (21 of 21 in the matrix). `validate-kvm` found a real bug: the boot probe left `xbegin` unscanned on this RTM-capable CPU, because the transaction it started aborted later with status 0, which the probe took for TCG's `mov`, so a program's `xbegin` ran unmediated. Fixed in #104 (rel32 128). Every boot printed one `EIDOLON_TIMER_STALE site=broker`: current count within about 0x1500 ticks of the armed one, IRR and ISR clear before arming, so the tick arrived after arming from an earlier one-shot. That confirms #102's reading. |
| 24 December 2026, GitHub runner, after the fix | AMD EPYC 7763 (nested KVM) | #104 | **Passed**, `host` and `Haswell` (about 32 s each): faulting answered `cpuid` (`mediated-fault=10`), the guard-only and faulting kernels give the same profile and answers, stepping, concurrency and recordings pass. 21 of 21 boots reached the prompt. Benchmark: every mode equal (0.11 s start-up, 0.16 s numeric, 0.19–0.23 s strings), nothing stepped. The `xbegin` fix itself was not exercised on this CPU, which has no RTM; the next Intel runner will. |

| 24 December 2026, GitHub runners, five dispatched runs of #106 | Xeon 8370C, Xeon 8573C, Xeon 6975P-C, EPYC 7763, EPYC 9V74 (nested KVM) | #106 | **All five passed.** On the three Intel runners the boot probe now scans `xbegin` (`scan=xgetbv,rdrand,rdseed,xbegin`): #104's fix verified where RTM exists. On the 8573C, single-step traps arrived without DR6.BS in many launches (`step-dr6-lost=1` to `9`); #106 takes them as step traps (earlier runs on that CPU ended the stepped threads check as a trap). |

R4.3 is validated under KVM (the EPYC runner). It has not yet passed on
Earnest's host, where the last run failed on the concurrency check fixed
in #103, and bare metal is not run.

#### Benchmark under KVM (24 December 2026, `61c018e`)

`tools/bench_mediation.py --accel kvm --cpu host --repeat 3`, medians:

| Workload | native | virtual | exact | record |
| --- | --- | --- | --- | --- |
| Script start-up | 0.06 s | 0.06 s | 0.06 s | 0.21 s |
| Numeric loop | 0.08 s | 0.08 s | 0.08 s | 0.23 s |
| String and table work | 0.12 s | 0.12 s | 0.12 s | 0.28 s |
| Launch-call loop | 0.04 s | 0.03 s | 0.04 s | 0.05 s |

No instruction was stepped in any mode: with CPUID faulting and no RTM
the script runner has nothing left to scan, as the
[mediation study](cpu-mediation-study.md) predicted. Recording adds
about 0.15 s to a script run, which is recording itself, not mediation.

Since `#102`, a runner that takes vector 64 while the count it armed has
not run out treats the tick as stale (acknowledges it and resumes, at
most eight times) and prints `EIDOLON_TIMER_STALE` with the armed count,
the count read back after arming, the current count and the timer's IRR
and ISR bits before arming. `EIDOLON_BROKER_PROBE_FAIL` now carries the
same values, so a fresh countdown that really expires shows as
`timer-current=0`.

### When boot fails under KVM

```
make diagnose-kvm
```

`tools/kvm_diagnose.py` builds and boots a small matrix that separates
the likely causes, a minute at most each: the default kernel at 1, 2 and
4 vCPUs, under `host` and `Haswell`; the same kernel with CPUID faulting
off (`guest-native-smp-guard`); the default kernel without the R4.4 boot
probes (`guest-native-smp-noprobe`, `-DEIDOLON_NO_BOOT_PROBES`); the
single-processor reference image; and one TCG boot for comparison. It
writes `<build>/kvm-diagnose/<UTC time>/report.json` and one serial log
per boot. A failed broker probe now prints
`EIDOLON_BROKER_PROBE_FAIL` with the vector, rip, error code, flags, rsp,
cr2 and the reply, and `kvm_validation.py` reports the guest's last
markers rather than QEMU's last warning.

### Running it automatically

Two ways. The first is recommended.

1. **A user timer on the AMD machine** (`tools/hardware/`). A systemd user
   timer runs `tools/hardware/kvm-validation-run.sh` nightly. That script
   fetches `origin/main` into a worktree of its own, `~/eidolon-kvm`, so
   your working tree is never touched, then runs `make validate-kvm`
   there and keeps each report. Nothing outside the machine can trigger
   it. It runs whatever has landed on main, and agents push to main, so
   it gets the same trust as your checkout. To install:

   ```
   mkdir -p ~/.config/systemd/user
   cp tools/hardware/eidolon-kvm-validation.{service,timer} ~/.config/systemd/user/
   systemctl --user daemon-reload
   systemctl --user enable --now eidolon-kvm-validation.timer
   loginctl enable-linger "$USER"   # runs while you are logged out
   ```

   Edit `ExecStart` in the service if the checkout is not `~/eidolon`.

2. **A GitHub self-hosted runner.** CI could then run the strict target.
   The repository is public, and GitHub advises against self-hosted
   runners for public repositories: a pull request from a fork can run
   code on the runner. If it is done anyway:
   - run the runner as a dedicated user that is in `kvm` and nothing else,
     or in a rootless container given only `--device /dev/kvm`;
   - make it ephemeral;
   - trigger the workflow only by `workflow_dispatch` and by pushes to
     `main`, never by `pull_request`;
   - require approval for workflows from outside collaborators.

   Not set up; it needs your decision and your GitHub settings.

## Bare-metal validation

Separate from the above, and not built. It needs a boot that Eidolon owns,
and a way to get its output back.

- **The Supermicro X10DRi** is the easiest target. Its BMC gives serial
  over LAN, which carries Eidolon's COM1 output, and `ipmitool chassis
  bootdev` with a power cycle chooses the next boot. A runner there is
  `ipmitool` plus the existing serial-console checks reading SOL instead
  of a QEMU pipe. Its Xeons are Intel, so this tests Intel CPUID faulting
  (`MSR_MISC_FEATURES_ENABLES`, from Ivy Bridge on) and the debug
  registers on real silicon.
- **The AMD machine** tests hardware CPUID faulting only if its CPU
  reports `GpOnUserCpuid` (Fn8000_0021 EAX bit 17). Linux does not show
  this in `/proc/cpuinfo`; `cpuid -1 -l 0x80000021` does, and so does
  Eidolon's contract line (`cpuid_fault=1 cpuid_fault_via=hwcr`). It is
  your desktop, and probably has no serial port, so a bare-metal run
  there would mean:
  - a one-shot boot of Eidolon (`efibootmgr --bootnext`);
  - Eidolon writing its transcript to a partition, since there is no
    serial port to read;
  - a reboot back into Fedora, which collects it.

  The second step needs a kernel feature that does not exist yet. Running
  it unattended reboots your desktop.

Recommended order: KVM on the AMD machine now; then the Supermicro over
IPMI for the first bare-metal reports; then the AMD bare-metal boot if its
CPU has `GpOnUserCpuid`.
