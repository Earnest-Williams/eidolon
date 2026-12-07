# Host model capability (G1/K2)

The opt-in Q35 images use COM2 to reach a model server on the Linux host.
`guest-model-link` supports foreground callers. `guest-model-resident`
also supports an explicitly granted resident on the multiprocessor image.
The default image has no model grant. Model text is data, not permission
to invoke tools, publish, or access files.

## Connect a local server

Start a model server on loopback. Create two FIFOs in a private directory:

```sh
link=$(mktemp -d)
mkfifo -m 600 "$link/model.in" "$link/model.out"
```

Boot the chosen image with `-serial stdio -serial "pipe:$link/model"`, then run:

```sh
python3 tools/model_host.py --pipe "$link/model" --port 8080 --model NAME
```

The adapter sends nonstreaming requests to `/v1/chat/completions` with a
fixed token cap. Only the operator chooses the model and loopback port.
The caller sends an ordered list of up to eight UTF-8 messages with
system, user or assistant roles. The whole request is limited to 4 KiB;
the reply can contain up to 64 KiB of text. Use fresh FIFOs when restarting
the guest and adapter.

## Grant and use it

- `run --time 20000 --grant model /work/CLIENT.elf`: stored one-shot client.
- `start --resident --grant model /work/CLIENT.elf`: on the resident image.
  The worker waits without blocking the console.
- `eid --grant model`: explicitly give that Luau shell session the binding.
  The grant ends when the shell exits. For example:

  ```lua
  local answer, err = model.complete({
      {role = "system", content = "Answer briefly."},
      {role = "user", content = "What is a serial port?"},
  })
  print(answer or err)
  ```

The model grant does not combine with child processes, extra threads, or
custom core placement. Finite launches can make four requests; residents
and the explicitly granted shell can continue to submit requests, one
at a time and at most every 100 ms. Model conversations remain in the
caller unless it stores them separately.

The native client submits packed messages in the mailbox using
`GU_MODEL_COMPLETE`: a one-byte message count, then a one-byte role
(1 system, 2 user, 3 assistant), a two-byte little-endian length and
exactly that many bytes for each message. Return zero means refusal;
otherwise subtract one to get the reply length. This distinguishes an
empty answer from a refusal. Fetch a nonempty reply with
`GU_MODEL_READ(offset, length)` in consecutive chunks of at most 4 KiB.
A zero-length read releases an outstanding reply. A retained reply is
also released at end, when replaced by its owner, or after 30 seconds
on the resident image. Do not assume a trailing NUL.

## Deadlines and recovery

| Limit | Default | Set with |
| --- | --- | --- |
| Eidolon's wait for one reply | 300 s | `set model.wait_seconds N`; `--model-wait N` per launch (1 to 3600) |
| The adapter's whole HTTP exchange | 240 s | `tools/model_host.py --timeout N` (1 to 3600) |

Foreground callers wait synchronously, without charging the time spent
waiting against a finite launch's budget. A resident yields to the
scheduler while it waits. The COM2 wire uses escaped delimiters, a CRC,
and a monotonically assigned request ID. A timed-out or corrupted reply
cannot become another request's reply. The link accepts a later request
without restarting the VM. CRC detects accidental corruption; it does
not authenticate the host or model.

## Verification

```sh
make -j4 OUT=out-g1 out-g1/guest-model-link/BOOTX64.EFI out-g1/guest-model-resident/BOOTX64.EFI
python3 tests/check_guest_model_link.py --machine pc-q35-7.2 --build-dir out-g1
python3 tests/check_guest_model_link.py --machine pc-q35-7.2 --build-dir out-g1 --resident
```

The tests use a deterministic loopback HTTP server rather than a live
model. On both NVMe sector profiles they check grants, exact replies,
corruption and timeout recovery, a console command during a held reply,
a three-message request, and a 40 KiB reply.
