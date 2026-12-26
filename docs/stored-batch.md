# Q35 stored program batch runner (J3)

The host runner stages a manifest's already-built programs and input bytes
in a disposable EidolonFS image. It boots the existing
`guest-native-launch` EFI on Q35 (TCG), then uses the resident's foreground
`run` once per case. The launch gets the default console grant and one
read-only file grant for its input. There is no write, directory, spawn or
interactive input grant. No Lub compiler is required.

```sh
make -j4 OUT=out-j3 out-j3/guest-native-launch/BOOTX64.EFI
python3 tools/check_guest_stored_batch.py cases.json \
  --machine pc-q35-7.2 --build-dir out-j3 --sector 512
```

The manifest is a nonempty JSON array. Paths are relative to the manifest
unless absolute. This batch format retains its own bounds. The guest also
enforces [operator limits](workbench.md#operator-limits). Both budgets are mandatory: `time_ms` is 1–60000 and
`memory_bytes` is 0–41943040. Case names must be distinct.

```json
[
  {
    "name": "echo-input",
    "elf": "echo.elf",
    "input": "example.txt",
    "time_ms": 4000,
    "memory_bytes": 1048576
  }
]
```

The runner writes one ordered JSON array to standard output. Each row has
`name`, `console`, `status`, `reason` and `receipt`. Status alone is
not an outcome: an abnormal stop can carry receipt status zero. The end
reason distinguishes `exit`, `fault`, `timeout` and `out-of-memory`.
Each end record must match the newest record read back from `launch
receipts`. For the current kernel the runner checks the factory policy
revision and both requested and admitted budgets against the manifest.
The J6 and S3 fixtures check their pinned ABI receipts. Admission refusals, malformed transcripts and host-side
timeouts fail the batch rather than being returned as guest terminations.

A disk holds at most 32 cases (64 files plus `/work`, below the
formatter's 84-entry limit). Payloads are limited to 4 MiB each and 32 MiB
per disk. Larger batches boot a new disk as needed; the boot-local receipt
number restarts. The runner compares each disposable disk with its
original bytes after the batch. Serial transcripts are under the build
directory's `serial` subdirectory.

The report records what appears on the console during the run, as one
ordered stream, without the launch framing and final teardown lines.
It converts serial CRLF to newline. At the pinned ABI, `GU_OUTPUT` in
`worker_step` (`guest/kernel_worker_dispatch.inc`) renders bytes other than printable ASCII, tab and
newline as `?`. The resident's `worker_line_end` also adds a newline
before its records if the program left a partial row. This is not a
raw stdout/stderr capture; an oracle comparison must account for those
rendering rules. A resident diagnostic printed during a run can appear in
the stream. The runner assumes trusted conformance manifests and programs:
program text shares the serial line with framing. It must not be used to
certify adversarial candidates or promote artifacts; the J5 controller
must compare its own evidence independently.

The **J3 Stored batch** workflow runs
`tests/check_guest_stored_batch.py`. The test builds C fixtures against the
existing native ABI, asserts exact console text and receipt results on
512-byte and 4 KiB NVMe sectors, exercises two successive disk groups, and
checks that admission refusal does not produce a program result. This is
Q35 emulation evidence, not physical hardware timing.
