# M42: Native versioned packages

The Q35 guest can install Luau packages from its EidolonFS inbox, switch
between installed versions, and import active entries with `require`.
The worker can stage inputs; only the controller installs or changes
the published package catalog.

## Quickstart

Build and test with the same tools listed in
[the guest Luau guide](guest-luau-m41.md):

```sh
make -j8 OUT=build-m42 check-guest-packages
```

To try your own module, make an inbox and a disposable disk image from
a local directory:

```sh
printf 'return {answer=42}\n' > main.luau
python3 tools/eid_pkg_manifest.py calculator 1.0 main.luau main.luau > manifest
python3 tools/mkefs.py scratch.raw --blocks 224 \
  --uuid 00010203-0405-0607-0809-0a0b0c0d0e0f \
  --file /work/inbox/calculator/1.0/main.luau=main.luau \
  --file /work/inbox/calculator/1.0/manifest=manifest
python3 tools/check_guest_luau.py --machine pc-q35-7.2 \
  --build-dir build-m42 --console scratch.raw
```

On the guest console:

```text
eidolon> install calculator 1.0
eidolon> eid
eid> require("calculator").answer
42
eid> :quit
eidolon> reboot
```

For a subsequent version, place both the manifest and its files under
`/work/inbox/calculator/2.0/`. You can stage them in the guest with
`fs.mkdir`, `fs.write` and `fs.write_at`, then seal and commit them as
ordinary workspace files. That commit does **not** install them.
At the controller, run `install calculator 2.0`. Use
`activate calculator 1.0` to select the retained old version without
reinstalling it.

## Format and authority

The manifest is ASCII, LF-terminated, with one space between fields:

```text
EIDPKG1
name calculator
version 1.0
entry main.luau
file LENGTH LOWERCASE_SHA256 main.luau
```

Rows are sorted by filename. One to eight regular files, up to 64 KiB
each and 128 KiB total, can be listed; the nonempty entry has to be
NUL-free `.luau` source. The manifest itself is at most 4 KiB. Package
names and version labels are at most 16 ASCII characters, and file
basenames at most 24. Each starts with a lowercase letter or digit;
the rest may also contain dots, hyphens and underscores. No nested
package filenames, no semver comparison and no implicit upgrade.
Only listed files are installed.

- The controller parses the **published** inbox manifest. It checks
  exact lengths and hashes of each input and reads back and rechecks
  the copied draft bytes. The files and exact manifest go under
  `/pkg/<name>/<version>/`. That directory is not overwritten.
- In the same EidolonFS transaction, the controller writes the sorted
  `/pkg/.catalog`, with each active name, version and manifest SHA-256.
  A validation failure aborts the draft before publication. A failure
  after a device publication fence is an I/O uncertainty, not a
  blanket promise of no physical writes; the filesystem recovery rules
  still apply. At most 12 names can be active, subject to normal EFS
  metadata and volume capacity. Old files and inbox inputs are retained;
  there is no automatic garbage collection.
- `require("name")` resolves only the currently published catalog. It has
  no path, host, or inbox fallback. The controller checks the catalog
  binding, manifest and entry bytes before returning source; the
  guest compiler compiles that source. Values cache per worker, and
  cyclic imports fail without permanently poisoning the cache.
  Other installed files are verified payloads, not yet exposed by a
  package-relative file API.
- A package runs in the same scoped Luau worker, not in the kernel.
  It receives no new privileges and cannot change `/pkg`. Hashes
  verify the declared bytes; they are not signatures or a measure of
  code quality. A matching-hash program can still fail or have a
  syntax error. Install does not execute it or run a health check;
  the operator can reselect an earlier verified installation with
  `activate`. This release does not do dependency version pinning or
  automatically roll back after an application error.

## Verification

`check-guest-packages` stages a >9 KiB module through the guest,
checks that a bad auxiliary file leaves the whole disk unchanged,
denies reading or overwriting package paths from the worker, and
tests the catalog over a guest reset and fresh QEMU process. It
verifies old-version retention, same-worker caching, two package
names with a transitive import, cyclic-import cleanup, manual
reselection after a broken module, and byte corruption of a committed
entry on a disposable copy. An independent inspector exports the
exact files and catalog.

Use a separate directory to run the power-cut fixture:

```sh
make -j8 OUT=build-m42-cut GUEST_PKG_TEST=1 check-guest-packages
```

Its fixture-only command parks after new data and metadata have been
flushed but before the new superblock is published. The harness kills
QEMU, mounts the same disk in a fresh process, proves the previous
version still imports, and retries the install. The normal build has no
fixture command. Both tests use 512-byte and 4 KiB NVMe sectors.
