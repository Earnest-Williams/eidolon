# Generated XOR variants and replay

The generated assembly came from the same XOR operation and finite width /
unroll grammar; the CPU model name was not an input to generation. This
directory includes the guest discovery image, cached decisions, and exact
EFI images that won the two workloads in the recorded QEMU environment.

With the same QEMU/OVMF setup as the evidence, use the following from the
repository root (substitute bulk for short to replay the other choice):

```sh
python3 tools/check_tune.py --machine pc-q35-7.2 --build-dir examples/xor-tuning --replay-only short
```

A different emulator, firmware, observed CPU, source or workload can change
the cache key. In that case, use `make check-tune` to regenerate a compatible
test cache. These are disposable QEMU fixtures only.
