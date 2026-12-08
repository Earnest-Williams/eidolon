# M56: Compile Luau source on native Eidolon

The `guest-native-source` profile compiles and runs source inside the
ring-3 worker. The resulting bytecode goes directly to the interpreter.
There is no JIT, no Linux compatibility personality, and no loader for
raw bytecode supplied by a user or file. The compiler and VM both come
from the checksum-verified Luau 0.748 archive.

At the serial controller:

```text
eidolon> eid
luau> local n: number=40; n+=2; return n
42
luau> fs.begin(); fs.write("answer.luau", "return 42"); fs.seal()
luau> :quit
eidolon> commit
```

A new session can run `:run answer.luau`, including after a cold boot.
Use `print` for output or return a scalar number/string. Each submitted
line starts a fresh Lua state. `:run` explicitly compiles a committed
text file up to 64 KiB inside the caller's `/work` scope. It does not
run newly written drafts, trigger on document open, or evaluate while
typing. Interactive input accepts one complete line at a time. This
profile exposes basic Luau libraries and `fs.begin/write/seal`, not
the full package shell, persistent REPL globals, or checked installs.
The older shell and M55 embedded fixture profile remain available.

The compiler and VM use separate bounded 16 MiB and 4 MiB arenas.
The compiler uses C++ exceptions and a resolver for the one
statically linked unwind image; the VM continues to use its protected
longjmp path. Static C++ lifetime is process-local and reset on
worker teardown. There is no general TLS, dynamic loader, ambient
host environment or thread creation. A failed compile, runtime
fault or deadline cannot publish a pending draft, even if an
ordinary error still leaves the prompt usable.

## Verify

```sh
make -j8 OUT=build-m56 check-guest-native-source check-guest-native-luau \
  check-guest-native-abi check-guest-luau check-guest-package-deps
```

Build with the M55 tools plus the recorded GCC 14.2 x86-64 C++ runtime
archives. Their hashes are verified from `vendor/native-cxx-gcc14.sha256`;
the archives themselves are not redistributed here. `M56_CXX_ARCHIVES`
can point at those exact files if installed elsewhere. The native
compiler links selected `libstdc++`, `libgcc_eh` and `libgcc` code from
that toolchain and selected musl C functions. No glibc is linked.
Compiler/toolchain portability beyond the recorded build is not yet
established. The linker refuses unsupported dynamic, TLS, relocation
and GNU-specific symbol requirements before stamping the static
artifact's generic ELF ABI marker. The QEMU check also audits the
machine instructions and kernel symbol references for the absence of
Linux syscalls and a compatibility personality.

The test submits source chosen after the image was built and reads
previously committed source. It verifies parser and compiler-semantic
diagnostics (including actual C++ unwinding), verifies that the same
session can recover but cannot publish its failed draft, checks the
APIC deadline and scope, and commits a valid script that is compiled
again after cold boot on both emulated NVMe sector sizes.

See [verification](../../evidence/m56-native-source/verification.txt).
