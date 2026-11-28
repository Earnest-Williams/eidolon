# Milestone 23: recipe-driven boot

M22's fixed sequence is preserved as its own fixture. In M23 the profile
number is an identity only: it does not select the tests to run or the
next build. The content decision comes from the live machine and a
versioned recipe table.

## Live facts and recipes

`knowledge/boot-recipes.json` lists a rule's observation, required result,
native target binding, priority, proof, and optional dependency on the
active binding. The build validates target bindings and service
requirements against the port knowledge catalog. The shared freestanding
C matcher takes only those rules, observations, and the active profile.
It produces a content change and a key scoped to the recipe's identity,
revision, observation and any declared active binding dependency.
An already active profile is a no-op. It never uses CPU model strings,
timestamps, generation numbers, or unrelated observations as input to
the recipe key.

On Q35 a fact can be unknown, absent, failed, or verified. Native CPU
tests prove the XOR binding; the portable capsule uses the selected
scalar or AVX2 implementation of low-word multiply and checks its
console output byte-for-byte. The tagged disk stores checksummed
observations and append-only records of accepted/rejected attempts.
Records are reconstructed from the selector journal and the candidate's
authenticated state before that candidate slot can be reused.
Corrupt or ambiguous records block further staging. Historical
rejections prevent repeat attempts with the same recipe and key, while
a different binding or version permits a different attempt. The disk
fixture is bounded to 24 attempts and stops rather than overwriting
the outcome history. The current profile number stays independent of
the monotonic attempt number.

Each successor still specializes embedded code through a fixed recipe
data profile, not by compiling or generating new instructions. It uses
the existing flush/readback, one-shot trial and watchdog flow. A
separately embedded, discovery-only recovery image is built into the
EFI selector; the guest composer has no path to change it. This is
reference-fixture separation, not a production hardware write
protection or signing guarantee.

## Verification

```sh
make OUT=build-m23 check-recipes
make OUT=build-m23 check-fe310-recipes
```

The Q35 test cold-boots a single tagged disk between configurations.
In each boot the host only observes; it does not stage, approve, or
reboot guests. Deliberately hang the scalar-bound portable trial
before health, observe watchdog rollback, and validate the resulting
on-disk rejection. An unchanged boot and a boot with only AES masked
have zero writes or flushes to the state drive (QEMU block counters),
identical disk bytes, and no guest-requested resets. Restore AVX2
without restoring AES; the planner installs a proven AVX2 binding,
then retries the portable recipe with the new binding and succeeds.
The next unchanged boot is again a no-op. Finally, corrupt the
confirmed image from the test harness, boot through the fixture
selector's separate recovery image, and verify no state-drive writes.

For FE310 the **same C matcher** with its FE310 recipe table chooses a
native M or software multiply profile from the live `misa` plus
computed self-tests. One XIP ELF runs on both a real emulated M path and
the same CPU with M/Zmmul masked; it forms a distinct in-RAM plan in
each case and drives the same portable program to `02ca`. FE310's
decision and use of the result are proven, not persistent flash
installation or reboot handoff. Physical boards and physical power
loss have not been tested.
