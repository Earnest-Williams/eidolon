# Eidolon M91: brokered ordinary Luau filesystem drafts

For current receipt and scope rules, see [M103 storage lineage](eidolonfs-lineage-m103.md). This note describes the historical milestone.

Eidolon is an experimental x86-64 UEFI operating-system seed. M91 joins the
native Luau REPL, restartable ring-3 broker, resident EidolonFS, and Q35 NVMe
without moving filesystem code out of the supervisor.

## Use

Build `make guest-native-broker-fs`. This is an opt-in image with ordinary
`fs.begin/read/stat/mkdir/write/write_at/seal/discard/generation` under
`/work`. It does not expose M90's separate append-only journal, which uses
its own image. The existing default `guest-native-source` is unchanged.

The worker can save a draft and seal it. It cannot publish. On the controller,
`commit ID` publishes the sealed draft with a caller-chosen increasing
decimal ID. Bare `commit` uses the next ID. After a lost acknowledgment,
`receipt ID` queries the durable outcome. A matching surviving receipt
settles it without another publication. In M100 an absent receipt reports
`EIDOLON_NATIVE_FS_UNRESOLVED` (unknown); do not resend under that ID.
Until storage lineage lands, a lost ID can be reused after rollback, and
its receipt then describes the new operation. If recovery cannot fence
the volume, no receipt is returned.
A different mutation transcript under an existing ID is refused; the
mismatched draft can be discarded or explicitly published under a fresh ID.

The ring-3 broker forwards each operation through the resident's checked
single-call gate. The supervisor owns the request, result, draft, and actual
filesystem I/O. A broker crash after forwarding leaves a resident result,
not a request to replay. For publication, the privileged controller stages
the fixed receipt file and draft together; both become visible in one
generation. The receipt stores the ordered mutation fingerprint and the
published generation. This profile has a 64-record ledger with bounded
refusal when full and no automatic eviction. A broker process restart can
preserve draft state; an actual volume remount can discard a volatile draft.

## Evidence

`make MACHINE=pc-q35-7.2 check-guest-native-broker-fs` exercises ordinary
writes, offset writes, sealing, controller publication and receipt queries on
512-byte and 4 KiB QEMU NVMe. It checks a surviving REPL through replacement
during a draft, lost commit acknowledgment, failed recovery fencing,
identical and conflicting cold replay, independent file/receipt inspection,
and an unchanged disk after replay. The fault controls are test-image only.
See the targeted results bundled here; the exact-archive gate report is
separate. No physical hardware was tested.

Step 4 now has Q35 acceptance evidence on the ordinary `fs` path in the
opt-in image. Default-image promotion and package I/O routing are not claimed.
Step 5 still needs a vendored C++ runtime, independent-host reproducibility,
and a project licence choice.
