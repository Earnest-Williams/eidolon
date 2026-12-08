# Milestone 22: boot, learn, compose, hand off, repeat

Run `make OUT=build-m22 check-generations` on a QEMU/OVMF development
machine (see the root README for dependencies). It creates disposable disk
images. Do not install these fixture images on a physical system.

The harness installs a fixed EFI selector and **one** untrained image and
state on a tagged VirtIO disk. The other slot starts empty. Once the VM
starts, its host observer does not edit the disk or issue reset commands.

| Running confirmed image | Observation | Image composed by the guest |
| --- | --- | --- |
| 1 | Run a checked XOR workload; distinguish genuine AVX2 from the scalar fallback. | 2: reads a scalar or AVX2 recipe from its own profile. |
| 2 | Use that CPU recipe, then execute the M21 EID1 capsule with a checked console callback. | 3: retains that recipe and runs the portable capsule at startup. |
| 3 | Recheck the chosen CPU path and the exact five-byte capsule output. | Stop here; the bounded experiment has no further recipe. |

Each candidate is a new PE image with a new SHA-256 and a separate state
sector containing its selected profile and the previous image and state
digests. Composition copies the verified current image and writes three
bytes in its fixed profile; it does not generate executable instructions
or invoke a compiler. Both CPU code paths and the portable interpreter
already exist in the seed. The candidate runs using the profile linked in
its actual loaded image, not a host command-line override.

The post-firmware kernel writes and flushes the inactive slot through its
native VirtIO block driver, reads back every written sector, then publishes
the pending pair in the existing two-record trial journal. Only then does
it request a Q35 reboot. The selector consumes one attempt, arms the
watchdog, verifies the exact pair and loads it. The trial kernel checks
image/profile/state agreement and reruns the service proofs relevant to
that profile before recording matching health. Another guest-initiated
reboot returns to the selector to promote the pair. The next generation
does not learn or stage its successor until the selector has committed
its promotion. The EFI selector does not change.

QEMU acceptance runs use the same untrained PE for Haswell and
Haswell with AVX2 masked; they produce different, independently
hash-checked generation-3 builds. A third run halts generation 3 before
health; the virtual hardware watchdog resets the VM, and the selector
returns to generation 2 without retrying the rejected image. The harness
checks the full persisted disk against an independent expected sequence
and cold boots each resulting disk to confirm it does not rewrite it.

This is a controlled single-core Q35 proof, not a self-hosting compiler,
general recipe planner, or bare-metal bootloader. The two slots preserve
the most recently confirmed parent during a trial, not every ancestor
or a permanent copy of generation 1. No claims are made about secure
boot, physical power-loss durability, or booting the trained image on
a different machine. The next architectural step is a richer persisted
observation record and a data-driven recipe planner using the port
catalog, with a separately recoverable floor.
