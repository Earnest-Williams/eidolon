# Lub S3 platform conformance (J4)

The **J4 S3 conformance** workflow compares the pinned Lub J2 compiler
with the independent S3 specification model, `lub0_model.py`, on a
Q35 image built from the Eidolon ABI pin. It uses the
[J3 stored batch runner](stored-batch.md). Each job checks all 388
hand-written cases and all 3,000 generated or mutated cases for its seed.
The matrix runs seeds `1` and `20261205`, each on both 512-byte and
4 KiB NVMe sectors. Neither repository's `main` is fetched as a dependency.

- Lub compiler, corpus and oracle: `6d8ae87b18a1e178edc11ae71db8eb1a442d8239`.
- Eidolon ABI and image source: `aa3ffa9a15c7805de1152cfcfb6f9cdf2cdea99c`.
- J0 admission wrapper: `227d966cb7588901c06d3f36de033b85f556cc8c`, compiled
  against the pinned ABI source.

The gate derives acceptance and expected results from the parsed source
and the model before looking at compiler or guest output. It tests *both*
kinds of refusal: the two exact 1 GiB statics are legal S3 but too large for
Eidolon's 4 MiB image window; the 1 GiB + 1 fixture fails the S3 limit itself
first. Every refusal must return status 1, use the expected diagnostic
category, and emit zero ELF bytes. Every accepted case must pass `elf-admit`
and then run as an actual stored program with its declared input granted
read-only, an 8,000 ms launch budget, and a 1 MiB anonymous-memory budget.

The expected console stream records the model's writes to descriptors 1
and 2 in call order. Reads from descriptor 0 use the input bytes and have
the native 4,096-byte per-call bound. Checked traps add the `lub1:` report
to the same ordered stream and exit with status 134; a normal status 134
is distinguished by its console text. At the ABI pin, `GU_OUTPUT` in
`worker_step` (`guest/kernel_worker_dispatch.inc`) renders bytes outside printable ASCII, tab and LF
as `?`. The console adds a newline to a partial final row before the
resident prints the termination record, and J3 converts serial CRLF to
LF. Two focused probes check interleaving, display normalization and the
placement of a trap report. The comparison is of presented console text,
not raw file descriptor bytes.

The runner requires an independently read-back receipt for each completed
launch, then compares its end reason, status and console text with the
oracle. A guest `timeout` is a distinct receipt end reason; a host timing
out while waiting for a receipt fails the test without assigning a guest
reason. The workflow preserves serial logs. Q35/TCG results do not prove
physical hardware performance.

With each pinned revision checked out into a separate directory, run:

```sh
python3 tests/check_guest_s3_conformance.py \
  --lub-pin /path/to/lub --eidolon-abi /path/to/eidolon-abi \
  --admission-tool /path/to/eidolon-admission --build-dir out-j4 \
  --seed 1 --sector 512
```

Use `--seed 20261205` and `--sector 4096` for the other matrix axes.
