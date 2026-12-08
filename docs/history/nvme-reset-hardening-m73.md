# M73: Harden NVMe recovery admission

M72 reset the quarantined controller and reconciled the interrupted
operation through durable receipts. M73 tightens when that recovery
may touch the controller and when it may return storage to clients.

- Before writing controller MMIO on recovery, check that the enumerated
  PCI function still reports the same identification, class/revision
  and BAR, with memory decoding and bus mastering enabled. On failure,
  do not touch the old BAR. Disable bus mastering on a terminal error
  only if the PCI function still matches; keep all DMA buffers reserved.
  This is a configuration check for the fixed Q35 device, not a hotplug
  or hardware-attestation mechanism.
- Separate confirmation of controller disable from queue initialization
  with an explicit memory fence. A successful controller reset still
  does not make an old filesystem mount or receipt authoritative.
- Fence the resident service when the driver reports uncertainty,
  including errors outside the final publication step. Reopen storage
  only after a durable remount, namespace validation and a successful
  replacement-service probe. A rejected probe does not advance the
  broker epoch. Retrying a failed filesystem fence or broker probe does
  not needlessly reset an already recovered controller.
- If supervisor-driven namespace rotation needs recovery, validate
  both durable namespace values before switching the service epoch.

## Emulation checks

```sh
make OUT=build MACHINE=pc-q35-7.2 check-guest-nvme-reset
```

The existing early, late and unconfirmed-disable cases now also
compare the entire disk across receipt resolution or refusal. The
expanded matrix adds, for each of 512 B and 4 KiB logical sectors:

- One successful controller reset followed by a refused mount fence
  and then a refused replacement-service probe. An ordinary request
  from each client returns storage unavailable until these gates pass.
  No service epoch advances before then and the controller isn't reset
  twice. The original durable receipt is found without writing.
- A mismatch between the old and newly discovered volume capacity.
  A test-only reported change exercises the binding check, without
  modifying the real disk. The controller goes offline for this boot;
  the peer cannot retry the reset or write to the backing image.
- A PCI identification mismatch at preflight. The broker refuses
  service on both client lanes instead of resetting the function at
  the old location.

Each of the twelve cases also cold boots a normal broker image and checks
the journal and generation. Injections are fixtures, not observations
of physical SSD failures. The PCI mismatch is simulated, not a live
PCI replacement. Standalone Luau,
IOMMU/late DMA validation and physical devices remain out of scope.

See [test results](../../evidence/m73-nvme-hardening/verification.txt).
