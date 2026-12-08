# G4: durable conversation records

The `guest-model-resident` image can record what a program noticed,
tried, or received from the model, and what the console operator wrote
back. This is the record side of the [proposal inbox](discovery-design.md#146-proposals-and-decisions).
There is no approver, policy change, command execution, or notification
path here. Text such as `approve; reboot` is just text.

Start a program with `start --resident --grant model,conversation /work/PROGRAM`
to give it both services, or give it `conversation` alone if it does not
need a model. The grant covers the image's one conversation store (not a
single conversation), and is never ambient, inherited by a child, or
available to package checks. Combining it with spawn, extra threads,
CPU placement or a write draft is refused. The console uses
`conversation list`, `conversation show ID`, and
`conversation reply ID TEXT`. The [host inbox](host-inbox.md) can also read
the log and append operator messages.

## Native interface

See [the ABI header](../guest/conversation.h). Capability bit 2048 is
advertised in the startup record. Calls use the native mailbox; no user
pointer is accepted, and the kernel supplies the author and timestamp.

| Call | Inputs | Success |
| --- | --- | --- |
| 27 open | Mailbox name: nonempty, within the limit below; lower-case ASCII or digits, with hyphen and underscore allowed after the first character | Existing or newly committed numeric conversation ID |
| 28 append | RDI: conversation ID; mailbox: nonempty opaque bytes within the payload bound | Newly committed entry sequence |
| 29 read | RDI: conversation ID; RSI: last sequence seen, or zero | Next entry sequence with a 40-byte metadata header then payload in the mailbox; zero and empty mailbox if caught up |

All three return `UINT64_MAX` on refusal. Failed reads return an empty
mailbox. IDs and sequences are 1-based positions in the shared log;
sequences can jump over another conversation's entries or creation
records. An agent entry names the executable's EidolonFS object ID at
launch; an operator entry has a zero executable ID. UTC nanoseconds are
written when available, zero otherwise. Sequence, not time, orders entries.
The console escapes bytes outside printable ASCII and literal backslashes
and quotes so stored data cannot issue terminal controls or imitate lines
of output.

## Storage and recovery

<!-- BEGIN GENERATED LIMITS: conversation -->

| Limit | Value |
| --- | --- |
| Conversation name | 32 bytes |
| Record payload | 2 KiB |
| Shared store including metadata | 64 KiB |
| Conversations | 16 |
| Records including conversation creation | 256 |

<!-- END GENERATED LIMITS: conversation -->

`/system/conversations-v1` is outside the normal `/work` file authority.
Its bounds are listed below. A full store refuses new records;
it neither truncates nor overwrites existing entries. Each creation or
append publishes the replacement in one EidolonFS transaction. A busy
draft or fenced filesystem refuses the change. A lost reply is not proof
that the append did not commit: read the log again before retrying an
append. Opening an existing name is idempotent; appending is not.
Rolling storage back separately also rolls its conversation log back.

The x86-64 on-disk format begins with seven ASCII bytes `EIDCONV`, one
version byte (1), and the SHA-256 of all remaining bytes. Each record is
40 little-endian header bytes (conversation ID, UTC nanoseconds, 16-byte
executable ID, 32-bit author, 32-bit payload length), then its exact
payload. Writer 0 is a creation record with name payload, no timestamp
or executable ID; writers 1, 2 and 3 are agent, console operator and
host operator. Guest call 29 reports both operator sources as author 2;
the console and host inbox preserve the distinction. ID, reference,
length and author validation or digest failure causes refusal, never a
replacement of a damaged store. The digest detects corruption; it is
not a signature against a trusted offline disk editor.

The G4 CI job runs the same stored fixture on Q35 with both 512-byte and
4,096-byte NVMe sectors. It holds a model response while using the
console, logs that model response, opens a fresh VM on the same disk,
records an operator reply, and opens another fresh VM to read the reply
from the stored program. It also exercises absent grants, exact record
bytes, console escaping, and corruption refusal. This is emulation with
a local model fixture, not a live model or a deployed Luau colleague.
