# Driver lab: from observations to a working loopback driver

This is the first concrete experiment in driver synthesis. The PCI transport
is known. The small protocol carried over it is deliberately unknown to the
learner. Two synthetic layouts reorder the data, doorbell, status and result
words, and choose different start/acknowledge opcodes and status values.

The host-side learner is given the desired operation (echo a 32-bit word),
eight scratch words, a small command alphabet, reset and ticks. It gets
observations through that bounded interface, not a register map, model
source as input, or QEMU access. It has a finite probe budget. It uses
three distinct passes:

1. Test candidate input/doorbell pairs and look for a delayed output and a
   distinct idle/busy/ready progression. A value that appears immediately
   after a write does not qualify as an output.
2. Corroborate the candidate on independent values. A low-byte mirror is
   not enough to satisfy a full-width echo.
3. Learn an acknowledge command and verify a second request without a
   device reset. When there are zero or multiple plausible recipes, refuse
   to generate code.

The two fixtures each took 224 screening trials, three corroboration
trials, and four acknowledge trials. The learner emits freestanding C
and a recipe evidence record. Neither the known transport scaffolding
nor the holdout test vectors come from the learner.

## What ran

A host-side synthetic model emulates the custom protocol over QEMU's
ivshmem PCI shared-memory device. After `ExitBootServices`, an Eidolon test
kernel runs the generated native driver against that device. The kernel
prints the embedded recipe identity; the host verifier checks the actual
starts, completions, and acknowledgements for five holdout values per
layout. QEMU tests include longer completion delays than the training
model, bounded timeout on a stalled device, and no use of the interface
when the transport is absent. Separately the learner refuses a permanently
stalled model and a model with two observationally identical outputs.
The host verifier also compares inferred recipes against hidden ground
truth for 64 seeded layouts.

```sh
make check
# or, after building the dedicated lab41 and lab83 EFI variants
python3 tools/check_driver_lab.py --machine pc-q35-7.2 --build-dir build
```

This is a narrow, repeatable synthesis test, not a new general QEMU
hardware model, not an LLM, and not unconstrained reverse engineering.
Inference and compilation are on the host; the generated driver runs in
Eidolon. The interface is only disposable RAM in a networkless VM. The
ordinary discovery image does not include either generated driver. There
is no physical probing, privileged bus broker for untrusted code, DMA, or
production driver installation. Only the one operation is known to work.

The useful next experiment is a protocol unknown in more than placement
and constants: for example, an operation with a different sequence,
while still giving the learner an explicit test oracle. Separately,
move the trusted experiment interface behind an isolated system service
before letting an agent propose experiments itself.

Transport reference: [QEMU ivshmem documentation](https://www.qemu.org/docs/master/system/devices/ivshmem.html).
