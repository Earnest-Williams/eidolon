# Start here

1. [What Eidolon is for](docs/purpose.md). Every plan is judged against it.
2. The "Now" section of [project status](PROJECT-STATUS.md): what was just
   finished and what comes next. A change that finishes or reorders that
   work updates the section in the same pull request, so the next agent
   doesn't need a separate hand-over.
3. The document for the area you are changing, linked from project status.
   Notes under `docs/history/` and `evidence/` record the past; they don't
   describe current behaviour.

# Development environment

**On Earnest's machine,** use `/home/earnest/.local/bin/sdc` for this
project's Python/Conda environment. Run it in the project root; it creates
`environment.yml`, generates the local `.envrc`, creates the Mamba/Conda
environment and runs `direnv allow`. If the environment already exists, use
`sdc -u`, also after changing `environment.yml`. `sdc -u` does not remove
packages; add `--prune-env` for that. Use `sdc -v VERSION` to select a
Python version; the default is 3.11. Avoid `sdc -f` unless intentionally
recreating the environment.

**In a cloud session** there is no `sdc`. If QEMU, OVMF or orjson is missing,
install it and then run the gate; don't report guest checks as unavailable:

```sh
apt-get update
apt-get install -y --no-install-recommends qemu-system-x86 ovmf clang lld binutils make
python3 -m pip install orjson
python3 tests/check_workbench.py --lub ../lub --build-dir build --accel tcg
```

The last command is the whole workbench session and takes a few minutes.
`make check` covers the base seed only; choose other checks from
[test the layer you changed](docs/current-verification.md#test-the-layer-you-changed).
See [SETUP.md](SETUP.md) for build prerequisites and archive provenance.

After changing a limit or a setting, run `python3 tools/doc_limits.py`; the
limits tables in the docs are generated.

# Compatibility

No version is stable until Earnest explicitly says so. There are no
milestone builds to stay compatible with. When changing a format, protocol,
command or API:

- don't add compatibility code, migration, version negotiation or feature
  gating for earlier versions unless he asks for it;
- don't treat an earlier milestone's behaviour as a constraint;
- see [no compatibility commitments yet](docs/current-verification.md#no-compatibility-commitments-yet).

# CI, emulator runs and failures

A Q35 gate run takes minutes under TCG, and CI (QEMU 10) can fail where a
local QEMU 8.2 passes. Each guess that needs CI to check it costs a full
cycle, so:

- **Get diagnostics before trying a fix.** When a failure is intermittent
  or shows only in CI, first make the failing path report what it saw
  (the values compared, the state at the point of failure), push that, and
  read it from the job log or the uploaded `serial` artifact. Fix from the
  evidence. The replay gate's `EIDOLON_REPLAY_STATE` line is an example.
  An intermittent failure is fixed when several reruns pass
  (`gh api -X POST repos/OWNER/REPO/actions/runs/RUN/rerun`), not one.
- **Poll CI; don't sleep for a fixed time.** Check the head commit's check
  runs every minute or two and stop as soon as all are complete or one has
  failed, for example:
  `gh api "repos/OWNER/REPO/commits/SHA/check-runs?per_page=100" --jq '[.check_runs[] | .status + ":" + (.conclusion // "-")] | group_by(.) | map({(.[0]): length}) | add'`.
  Do the same for local background runs: poll their result file, not a
  fixed sleep.
- **Put a short timeout on anything interactive that could block.** A
  console command that may wait (a launch while a draft is held, a replay,
  a prompt) gets a deadline sized to the step, not the whole job's, and a
  hang is diagnosed at once: dump the Python stack
  (`faulthandler.dump_traceback_later`) or read the serial transcript,
  rather than waiting out a long timeout and retrying. `Serial.wait`
  already gives up after 25 s; loops around it (`slow_wait`) need a bound
  that fits the case.
- **A kernel that stops responding** can be located with QEMU's monitor.
  Add `-monitor unix:/tmp/qemu.sock,server,nowait` to the QEMU command,
  read `info registers` over that socket a few times, and link the image
  again with `lld-link`'s `/map:FILE` to turn RIP and data addresses into
  symbols. This found a static-buffer overrun that had left the kernel
  spinning (#109).

# Kernel C

The kernels are built for a Windows target with `/nodefaultlib`, so code
the compiler turns into a library call fails to link:

- assigning a large struct becomes `memcpy`. Copy it with `bytes()`;
- a stack frame over 4 KiB calls `__chkstk`. Put large buffers in static
  storage, and check every copy into one against its size.
