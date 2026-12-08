# The resident Luau colleague

Build `build/guest/native-script.elf` and
`build/guest-model-resident/BOOTX64.EFI`. Put the interpreter at
`/work/bin/luau.elf` and [the colleague script](../agents/colleague.luau)
at `/work/agents/colleague.luau` on the EidolonFS volume. Connect COM2 to
the model adapter described in [Model link](host-model-capability.md).
To talk from another machine, use the [host inbox](host-inbox.md).

```text
start --resident --grant model,conversation,file:/work/agents/colleague.luau /work/bin/luau.elf
conversation list
conversation reply ID What produced this executable?
conversation show ID
```

The interpreter runs exactly one script, using the sole read-only file
grant as the script operand. It does not resolve a pathname from the
command line. It closes that grant after reading up to 64 KiB of NUL-free
source and does not expose the shell's file or package bindings. The
model and conversation bindings require their own grants. The stored
interpreter backs its first 256 KiB of VM heap at startup, charged to
the job, so short exchanges use a stable working set. Larger workloads
can still fault in more memory under the same budget. Conversation
text and model replies are data, never source.

`conversation.open(name)` returns an ID; `conversation.append(id,text)`
returns the sequence. `conversation.read(id,after[,poll_ms])` returns
`{sequence, author, text}`, where `author` is `operator` or `agent`.
Refusal is `nil, error`; no entry is `nil` without an error. In a
resident job, a nonzero poll (at most 1,000 ms) suspends the caller when
there is no entry and returns `nil` when the interval elapses. The
caller then reads again. It does not monopolize the console or poll
storage in a tight loop.

Run one instance of the colleague for the named conversation. It
answers outstanding operator entries in order. It sends the newest
complete turns that fit in the model link's eight-message and 4 KiB
limits; a reply is kept to 2,048 bytes without splitting a UTF-8
character. A restart rebuilds the backlog from the durable log. Add `--keep` to
the start command to [bring it back at boot](native-launch-contract.md#kept-jobs). If
interrupted between model completion and durable append, the unanswered
entry is sent again. This is not an exactly-once model invocation.

If the model refuses or returns an empty reply three times in a row for
the same entry, the colleague appends a notice beginning `[colleague] `
that says so and why, and moves on. Notices close their entry but are
not sent to the model as history. Entries carry no reply-to link: an
agent entry answers the oldest unanswered operator entry, and one that
arrives when nothing is unanswered (another program with the
conversation grant writing to `colleague`, say) is ignored. Another
program writing there while a question is unanswered would be taken as
its answer, so give the conversation grant for this name to the
colleague alone.

The volume's conversation store is shared and limited to 64 KiB and
256 records. One otherwise empty store can hold at most 30 complete
turns with 2,048-byte replies. A full store refuses the next append
and the colleague stops rather than dropping recorded history. The
one-hour test uses short replies; it does not test store retention.

Run `make check-guest-colleague` to check a held model response,
queued operator input, history on a cold restart, a foreign agent entry,
the notice after three refused attempts, and 12 further
exchanges with no frame growth on 512-byte and 4 KiB NVMe sectors. The opt-in soak job sends one entry per
minute for an hour and checks console responsiveness and frame counts.
Dispatch it manually on the default branch, or add `<!-- run-l1-soak -->`
to the body of a same-repository draft PR before pushing its next commit.
Both use a local deterministic HTTP fixture, not a live model.
