# Eidolon development checkout

The project lives at the repository root. Start with [project status](PROJECT-STATUS.md)
and the [build and verification guide](docs/current-verification.md).

## Environment

Run `sdc` in a fresh checkout to create the Python 3.11 Mamba/Conda environment
and allow direnv. If the `eidolon` environment already exists, run `sdc -u`.
After changing `environment.yml`, run `sdc -u` again. The generated `.envrc`
and `.direnv/` are local and ignored by Git.

The Conda environment supplies Python. Install the native tools on the host:
Clang, LLD (`lld-link` and `ld.lld`), Make, a C/C++ compiler, binutils,
QEMU system x86-64 and matching OVMF firmware. See the build guide for details.
The native runtime archives and Luau/musl sources are bundled under `vendor/`.

```sh
make -j4
make -j4 check
```

The focused tests for the imported checkpoint are:

```sh
make -j4 check-guest-native-source check-guest-native-promotion \
  check-guest-native-bootstrap check-native-backing-spans check-frame-pool-host
```

Outside an activated shell, prefix commands with `direnv exec .`.
Build output and local setup logs live under the ignored `build/` directory.
The full release gate is separate; see the verification guide.

On the initial host, GCC's AddressSanitizer/UndefinedBehaviorSanitizer libraries
were unavailable. Clang's sanitizer probe works; use `HOST_CC=clang` with the
focused command above on this host. This is a Make override and does not change
the imported source or install system packages.

Initial checkout validation on 2026-11-28: `make -j4 check` and the focused
command with `HOST_CC=clang` both exited successfully. Vendor archive hashes
also passed. Logs are in `build/setup/`; this is not a full release-gate verdict.

## Imported source

- Archive: `eidolon-task2-native-stack-backing.zip`
- SHA-256: `90d5e15c632f484685acd21edc3017b53a085c675494d6c8bc01c3d571142087`
- Imported on: 2026-11-28
- The archive's `eidolon-os/` prefix was removed during extraction.
- Source files, vendor inputs and historical evidence are preserved as supplied.
- The original ZIP remains outside the repository in Downloads. Archive-based
  release verification must use the exact ZIP whose hash it reports.
