# Saving a sealed workspace across a reboot

One controller-owned checkpoint can hold a sealed
[copy-on-write workspace](history/native-workspaces-m105.md) on EidolonFS. Save it
after sealing and leaving the worker. Saving is explicit and does not apply
any of the staged edits to the live directory.

```text
eid-workspace /work/project
# At the Luau prompt:
h = fs.granted()
fs.dir_create(h, "review.txt", "proposed text")
fs.dir_seal(h)
:quit
# Back at the controller:
workspace save 7
reboot
workspace status
workspace publish 7
receipt 7
```

The example assumes operation ID 7 is unused in the current storage
history. Use the same ID and an explicit `@LINEAGE` qualifier when the
controller requires one. `workspace status` reports the checkpoint's ID,
history and saved generation, even when another RAM draft is sealed.
Status does not consume either draft. Only a separate `workspace publish` applies
the edits. `discard` still drops RAM staging only; use `workspace drop`
to discard the saved checkpoint without applying its edits. You can drop a
damaged checkpoint file, but the command refuses a directory or a multiply
bound file at the checkpoint path.

The resident stores a bounded, checksummed edit log under
`/system/native-workspace`, with the original operation ID, lineage,
generation, volume, directory binding and edit operands. Saving advances
the live generation once but changes no workspace files. The saved
checkpoint is publishable only if that exact save generation and original
directory binding still hold. Another live publication or a new lineage
makes it stale. This slice deliberately refuses instead of merging new
changes or reusing the request in a different history. Ordinary native
draft publication waits for the saved checkpoint to be published or
dropped, so it cannot consume the checkpoint's receipt ID.

The filesystem root that applies the edits also removes the checkpoint
and records the receipt. If the broker stops before publication, the
checkpoint is still saved and no receipt is committed. If the broker loses
the reply after publication, query the original receipt rather than enqueueing
another write. On a lost save or drop acknowledgement, use `workspace status`
to inspect the selected root. A cold boot does not resume a Luau worker or
automatically publish anything.

This is not a durable mounted branch or a rollback snapshot. It needs no
separate pin: publication is allowed only on the exact, still-current
saved base. It does not promise to survive restoration of a whole old disk
image or a loss of the newest storage history. There is one saved slot and
the usual eight-edit, 4 KiB-per-edit workspace bound.

`make check-guest-workspace-checkpoints` checks both Q35 NVMe sector sizes,
cold checkpoint recovery, a wrong operation ID, both sides of a broker
failure, and explicit drop after the directory binding becomes stale. It also
loses acknowledgements at the prepare and root-selection fences during
both save and drop. The tests compare the recovered status and workspace
bytes with an independent disk reader and verify that an uncertain save
leaves no RAM copy that can still publish. Capacity refusals write nothing:
a save that runs out of data blocks keeps the sealed RAM draft, and a
publish refusal leaves the saved checkpoint available to inspect or drop.

A separate cut at each successful fence parks the test guest before it can
continue or reply. The harness kills QEMU with SIGKILL and cold-boots the same
disk in the production image. Before root selection the old checkpoint
state survives; after root selection the new state survives. This tests VM
process loss after completed NVMe flushes, not physical-media power failure
or torn writes inside a flush.
