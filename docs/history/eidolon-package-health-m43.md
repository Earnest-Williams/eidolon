# M43: Check packages before publication

Use the checked commands at the Q35 serial controller prompt, not the
`eid>` prompt. Stage the package in the same published inbox as
[M42](eidolon-packages-m42.md). For example, if an existing module
`invoice` exposes `total()` and uses the candidate `calculator`:

```text
eidolon> install-checked calculator 2.0 require("invoice").total()==42
eidolon> activate-checked calculator 1.0 require("invoice").total()==42
```

`install-checked` validates the manifest and every file, and prepares a
new immutable version plus the updated catalog in a single EidolonFS
draft. `activate-checked` verifies and selects a retained version. Both
always import the candidate first. If supplied, the rest of the line
after the version is a Luau expression and must return boolean `true`.
With no expression the command checks import only. The serial line is
limited to 255 bytes total. A same-version checked activation still runs
the test, but a pass does not consume a generation. Unchecked `install`
and `activate` are still available for explicit manual use.

## What the check can see

One fresh bounded ring-3 Luau worker starts with an empty module cache.
`require` resolves against the **actual proposed draft**; this includes
dependency lookups inside existing consumers. The resolver revalidates
the catalog binding and entry digest before returning source, exactly as
in the normal mode. Each module in the check gets its own writable
globals with a read-only shared library environment. Module assignments
therefore cannot replace operator check globals or those of other
modules. This does not change ordinary REPL semantics.

The health worker has no workspace grant, no `fs` binding, no serial
input, and no publication operation. It can only ask for named package
entries and send bounded output; the kernel rejects other service
requests. The normal per-worker CPU, memory, trap and output limits
apply for the entire check, with a separate 512-request limit on package
reads. The Luau deadline remains a failure even if code catches its
error. Output text is diagnostic, not the success signal.

The controller serializes the check and commit. A successful process
exit from the built-in runner means the import and any expression
completed; the controller then commits the same still-private draft,
without rebuilding it or resolving again. The filesystem was never
switched to the candidate for testing. Compile/runtime errors, false or
non-boolean results, and timeouts discard the draft. As in M42,
device errors during the subsequent commit follow the filesystem's
normal recovery semantics.

This checks the consumer behavior that the operator names, not every
possible consumer or all runtime behavior. It does not add signatures,
dependency pinning, detached approval receipts, automatic check
discovery or package garbage collection.

## Reproduce

```sh
make -j8 OUT=build-m43 check-guest-package-health check-guest-packages
make -j8 OUT=build-m43-cut GUEST_PKG_TEST=1 check-guest-package-health
```

The Q35 tests use 512-byte and 4 KiB logical NVMe sectors. The
incompatible candidate's entry imports but drops a function that a
previously installed consumer calls. The check rejects it and the old
version still runs after a fresh boot. The compatible candidate and
checked rollback are cold-verified; the final catalog is independently
exported and compared against its exact manifest digests. The test-only
build also kills QEMU after the check passes and the draft data has
flushed, but before the superblock is published. The old version survives
that interruption, and the same checked command succeeds on retry.
