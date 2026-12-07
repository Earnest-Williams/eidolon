# Host model capability (G1)

The opt-in `guest-model-link` Q35 image lets a stored foreground program
request one text completion at a time from a model server on the Linux
host. The default image and its grants are unchanged. The model's reply
is data; it brings no ability to invoke tools, publish, or access files.

## Connect a local server

Start a model server listening on loopback. The adapter sends one user
message to its `/v1/chat/completions` endpoint with streaming off. The
operator chooses the local port and model name; the guest cannot choose
a destination, change the HTTP request shape, or select a model.

Create two FIFOs in a private directory on the host:

```sh
link=$(mktemp -d)
mkfifo -m 600 "$link/model.in" "$link/model.out"
```

With `guest-model-link/BOOTX64.EFI` in the boot image, give QEMU COM1
for the console and COM2 for the adapter: `-serial stdio -serial
"pipe:$link/model"`. After starting QEMU, run:

```sh
python3 tools/model_host.py --pipe "$link/model" --port 8080 --model NAME
```

In Eidolon, use `run --time 20000 --grant model /work/CLIENT.elf` for
a stored client. The launch's capability table includes `GU_CAP_MODEL`
only when explicitly granted. The client places UTF-8 prompt bytes and
their length in the mailbox and calls `GU_MODEL_COMPLETE` (see
[`guest/model_link.h`](../guest/model_link.h)). The return is 1 with
the exact reply bytes and length in the mailbox, or 0 on refusal.
An empty successful reply is distinct from refusal. Do not treat
reply text as authority or assume it is NUL-terminated.

The prompt may be at most 512 bytes and the reply at most 1,024 bytes.
The adapter asks for up to 128 tokens. Each launch can make four
requests. A complete error response permits a later request. A partial
exchange, invalid serial reply, or timeout disables the link until the VM
is restarted, so a late reply cannot reach another sandbox. Use fresh
FIFOs when restarting the VM and adapter. The model link does not yet
support a resident worker or persist a conversation.

## How long Eidolon waits

Two limits apply to each reply, and both can be changed.

| Limit | Default | Set with |
| --- | --- | --- |
| Eidolon's wait for one reply | 300 s | `set model.wait_seconds N` for the system; `run --model-wait N` for one launch (1 to 3600) |
| The adapter's wait for the model | 240 s | `tools/model_host.py --timeout N` (1 to 3600) |

Keep the adapter's limit below Eidolon's. When the adapter gives up
first it sends a complete error response and the link stays usable. When
Eidolon gives up first the link is disabled until the VM restarts.

The foreground console waits while an exchange is in flight. The program
is not running during that time, so the wait is not charged to the
launch: its `--time` budget is extended by however long the model took.
A launch with `--time 2000` can still wait five minutes for a reply.

## Verification

```sh
make -j4 OUT=out-g1 out-g1/guest-model-link/BOOTX64.EFI
python3 tests/check_guest_model_link.py --machine pc-q35-7.2 --build-dir out-g1
```

The test uses a deterministic localhost HTTP server, not a live model.
It verifies exact mailbox bytes (including a zero byte and UTF-8),
positive and negative grants, request limits, response failures, the
system and per-launch waits, the adapter's own timeout, late replies, and unchanged on-disk state on both Q35 NVMe sector profiles.
