# Development environment

Use `/home/earnest/.local/bin/sdc` when setting up this project's Python/Conda
environment. Run it in the project root; it creates `environment.yml`, generates
the local `.envrc`, creates the Mamba/Conda environment and runs `direnv allow`.
If the environment already exists, use `sdc -u`. After changing dependencies in
`environment.yml`, run `sdc -u` to update the environment. `sdc -u` does not
remove packages; add `--prune-env` to remove packages that are no longer listed
in `environment.yml`.
Use `sdc -v VERSION` to select a Python version; the default is 3.11.
Avoid `sdc -f` unless intentionally recreating the environment.

See [SETUP.md](SETUP.md) for build prerequisites, commands and archive provenance.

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
