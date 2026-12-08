# Conversations from the Linux host

Use the `guest-model-resident` image and the
[private COM2 pipes](host-model-capability.md) already used by the model
adapter. Start the adapter as your own account, with the same model
arguments as before and this additional option:

```sh
install -d -m 700 "$HOME/.eidolon"
python3 tools/model_host.py --pipe "$HOME/.eidolon/com2" --port 8081 \
  --model YOUR_LOCAL_MODEL --inbox-socket "$HOME/.eidolon/inbox.sock"
```

Only your Linux account can open that socket. The parent directory must
be owned by you and inaccessible to other users. There is no TCP
listener. To use the inbox from another machine, SSH to the Linux host
as that account and run the commands there:

```sh
python3 tools/eidolon_inbox.py --socket "$HOME/.eidolon/inbox.sock" list
python3 tools/eidolon_inbox.py --socket "$HOME/.eidolon/inbox.sock" show 1
python3 tools/eidolon_inbox.py --socket "$HOME/.eidolon/inbox.sock" reply 1 "What did you find?"
python3 tools/eidolon_inbox.py --socket "$HOME/.eidolon/inbox.sock" follow 1 --after 0
```

`show` and `follow` output one JSON record per line. `--after N`
resumes after the last sequence you saw. `follow ... --notify COMMAND
ARGS...` can run a fixed local command for each agent record; the JSON
goes to its standard input, never into shell syntax or arguments.
Choose a command that treats its input as data; if it fails or takes
more than five seconds, `follow` reports that and carries on. By default
`follow` processes the existing history too; pass the last seen sequence
to avoid old notifications. When Eidolon or the adapter stops answering
(booting, busy, restarting), `follow` says it is waiting and retries,
backing off to every five seconds. Before resuming it checks that the
conversation ID still has the name it had when `follow` started, and
exits if not, instead of silently following a different conversation.
A guest refusal still ends it. `show` and `reply` do not retry.

The adapter removes a socket file left by an adapter that was killed:
one that exists but that nothing answers on. It never removes a socket
another adapter is serving, or a file that is not a socket.

This is operator access. Anyone with the private socket, or with raw
access to the VM's COM2 pipes, can read the conversations and append
operator messages. Use the resident image with a trusted host; no other
machine or sandbox gets this authority merely by receiving a model
response. The adapter does not offer a shell or accept commands from
Eidolon. It forwards only the inbox operations and model frames.

The resident records host replies as operator entries with host
provenance. A `recorded N` acknowledgement means Eidolon published
sequence N. A refusal is not shown as sent; a lost acknowledgement or
storage I/O error can leave the outcome unknown, so use `show` before
retrying. Restarting the colleague or adapter does not increase the
[conversation store's limits](conversation.md) or guarantee that an
accepted question leaves room for the answer.

On COM2, frame kinds 4, 5 and 6 are list, read after sequence and append.
The host allows one inbox operation in flight. Each reply echoes its
kind and request ID, with a leading EidolonFS status byte. Requests use
little-endian unsigned 64-bit conversation IDs and read cursors. List
has no request payload; append carries the ID and text. Model completion
can still wait on HTTP while the host talks to the inbox; serial frames
are not interleaved. Malformed frames do not extend the conversation.

`make check-guest-inbox` tests both Q35 NVMe sector sizes with a
deterministic model fixture, including live following, invalid frames,
cold-boot history and full-store refusal. `make check-inbox-host` checks
the host tools without a VM: stale and live sockets, `follow` through
unanswered requests and a failing notifier, and `follow` stopping when
the ID names another conversation.
