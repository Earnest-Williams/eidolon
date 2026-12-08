# M92: brokered Luau package reads and default-promotion review

M91 proved recovery on ordinary native Luau filesystem drafts, but package
resolution and source reads bypassed the broker. M92 forwards those
operations through the same gate, including reads from the proposed
package catalog in a checked-install health worker. Ordinary writes stage
package ingress in the same scoped `fs` workflow. Only the controller
can publish the draft or perform package installation and activation.

A broker replacement after forwarding does not rerun the resident
operation. A fresh broker can be probed on a later request if a prior probe
failed. When recovery changes the visible generation, the resident drops
the cached transfer and does not recycle old package view IDs in the same
VM. A remount that destroyed the health worker's candidate draft refuses
that view. The established serial publication prefix remains compatible
with earlier tooling; the new ID is appended.

## Evidence

On 512-byte and 4 KiB QEMU NVMe, the new ingress test writes a package
manifest and module through the Luau draft API, verifies installation is
refused while the draft is pending, and publishes it with a controller
receipt. It then loses the broker reply during checked installation's
package read, verifies successful replacement without losing the
candidate, and requires the installed module after a cold boot without
changing disk bytes. The separate parity target runs the existing native
source, REPL, OOM, package health, modules, exact dependencies, shared
objects, codecs, re-encoding and inspection suites on this same image.

```sh
make MACHINE=pc-q35-7.2 check-guest-native-broker-fs check-guest-native-broker-parity
```

Both suites are in the release gate. No physical hardware was tested.
At M92 the opt-in image still refused publication when all 64 receipt slots
were used. [M93](native-receipt-retention-m93.md) supersedes that limit on
continued publication; consult the current roadmap for promotion. The controller's
package maintenance is fenced before entry, but package install, removal
and re-encoding do not use the ordinary draft receipt protocol. EidolonFS
remains resident.
