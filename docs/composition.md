# Hardware-to-build plan v1

The Q35 discovery kernel emits one versioned JSON recipe after the PCI scan.
The recipe selects logical code components. It is not a runtime binding
table, a boot image, or a compatibility assertion about unknown hardware.

```json
{"cells":["kernel-core-x64-v1","pci-mech1-discovery-v1","seed-uefi-x64-v1","virtio-blk-pci-modern-probe-v1"],"profile":"q35-x86_64-v1","schema":1}
```

Base discovery uses the kernel core, PCI configuration mechanism 1, and the
UEFI seed. A device that matches the modern VirtIO block probe adds precisely
one optional component. The compatibility test is the same PCI capability
check that produces the device binding. It does not do block I/O or check
negotiated features. A PCI scan with no compatible device still emits the
base discovery requirements. That base recipe isn't a production boot with
persistent storage.

The kernel accumulates requirements as a set and emits a single canonical
record in lexical order. It emits PCI addresses and per-device bindings in
separate serial records. Moving a device to another slot or behind a bridge
changes its runtime binding, not the plan bytes. Adding a second compatible
device adds a binding, not a separate copy of the code. Unsupported hardware
remains visible in the inventory but contributes no optional requirement.

Run `make check` to exercise the actual Q35 layouts and host validation,
or extract a recipe from one completed boot log:

```sh
python3 tools/build_plan.py build/serial/bridge-decoy.log > plan.json
```

The parser checks the version, known schema and exact encoding, and rejects
missing, repeated, malformed or unsupported recipes. It does not establish
authenticity. Treat the serial output as diagnostic input. The eventual
builder should get requirements through a system service, not trust a log
supplied by a script or agent. Equal canonical bytes mean equal logical requirements, not
identical build inputs. A future build/cache key also needs component source
or artifact digests, ABI versions and build configuration. The next slice
can map those identifiers to checked source recipes and use the emitted
plan to assemble a candidate; only then should the separate trial selector
let it become the confirmed system.
