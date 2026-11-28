# EidolonOS native scripting and CLI

> **Historical design note.** For the implemented M91 state and its limits,
> see the [current runtime guide](current-runtime.md). The original proposal follows.


Status: architecture decision for the first host prototype; **Luau is the
preferred candidate, not a committed guest dependency**. The Q35 boot image
does not contain a scripting VM or an executable-memory API.

## Decision

The native command interface is an embeddable programming environment, not a
faster implementation of POSIX shell. It runs a script, a one-liner, or an
interactive session with the same language semantics and system API. Prototype
it in **Luau**, with its interpreter as the baseline and optional native
generation for functions where it pays. Keep LuaJIT as the comparison and
fallback candidate. Design the OS service interface so choosing a different
runtime does not change the kernel or service protocols.

Keep three lanes independent:

- **Compatibility:** POSIX scripts and Bash run under their own interpreters
  once the process, filesystem, and compatibility APIs exist. They keep byte
  streams, quoting, redirects, and exit statuses. Bash is neither the native
  language nor a firmware or kernel dependency.
- **Native CLI:** `eid` opens a Luau REPL; `eid run script.luau` executes the
  same language non-interactively. Examples are proposed interfaces, not
  existing commands. Canonical command definitions have a name, help,
  parameter types, and a service action, exposed consistently to scripts and
  the REPL. For external programs use explicit argv, not interpolated shell
  text; users who want shell evaluation can request the shell explicitly.
- **Portable hardware cells:** WASM/IR and the existing specialization plan
  remain separate. A script may request a cell build via a service; its
  language bytecode and JIT machine code are not a portable cell format.
  Cranelift can remain useful for cells without becoming the CLI engine.

The shell inspiration is [Nushell's structured
pipelines](https://www.nushell.sh/book/pipelines.html), not its grammar or runtime.
Compose structured values in-process; render at the terminal edge rather than
parsing column spacing inside the pipeline. At a subprocess boundary pick a
format explicitly, such as bytes or JSON Lines. Treat 64-bit device IDs and
offsets as typed host values or exact encoded integers, not Lua numbers.
Start with synchronous command calls; add bounded streams and cancellation
before promising live pipelines or subscriptions in scripts.

## Why Luau, and when to switch

| Candidate | What it gives us | What to establish |
| --- | --- | --- |
| Luau | An embeddable bytecode interpreter, gradual typing, and opt-in native code on supported x64/arm64 hosts. Native generation compiles selected functions; it is not a tracing policy that automatically finds hot loops. | First measure the host build. Then prove the code allocator, interrupt and unwind behavior, and custom guest port. The interpreter must stay useful even if guest native code is unavailable. Luau is not drop-in compatible with all Lua libraries. |
| LuaJIT | A Lua 5.1-family runtime with a tracing JIT and interpreter. A useful control for sustained loops and dynamic workloads. | Native port effort, trace variability in real commands, and a restricted embedding without FFI, package loading, or OS-facing libraries. Its CLI defaults are not our authority model. |
| New language | Full control over shell syntax, types, ABI, and tooling. | Only consider it if experiments show that neither runtime can meet specific requirements without substantial surgery. Reserve the project effort for Eidolon's actual system API first. |

Primary references: [Luau native-code
behavior](https://luau.org/performance/), [Luau function
annotations](https://luau.org/attributes/), [Luau embedding
boundary](https://luau.org/sandbox/), [LuaJIT runtime controls](https://luajit.org/ext_jit.html),
[LuaJIT FFI](https://luajit.org/ext_ffi.html), and [Wasmtime on custom
platforms](https://docs.wasmtime.dev/examples-minimal.html#building-wasmtime-for-a-custom-platform).

## Execution and authority

- Compile source to bytecode and run it in a userspace worker. Source loading,
  command evaluation, inspection, and script invocation are first-class even
  when a function interprets. For a first native profile, use Luau's
  `@native` annotation in compute-heavy scripts and report whether native
  code actually ran. Later a profiler may recommend native compilation; do not
  call that a tracing JIT. `interp` and `native-if-available` are proposed
  execution modes, not language dialects.
- Put the REPL and worker in an ordinary process/address space, including an
  agent's scripting workers. Bind a small versioned service API, not raw
  kernel calls, unrestricted FFI, or ambient handles. The service layer still
  validates request data and checks capabilities when the call is made; neither
  a compiled closure nor a code-cache hit can grant an operation. An agent
  worker gets only the handles for its job, not agentmode's ambient authority.
- The OS scheduler and isolation are the hard boundary. Use per-run CPU,
  memory, and output budgets and per-call I/O deadlines. A language instruction
  budget does not interrupt a stuck host binding; the supervisor can terminate
  the worker independently. Do not load untrusted bytecode as a substitute
  for compiling source through the chosen runtime.
- Give the worker only the OS's constrained JIT allocation interface, with
  write/executable separation. Publish code only after sealing it; discard a
  worker and its code together on failure. Keep compiled code process-local
  initially. If a persistent cache is needed later, key by compiler version,
  sources, ABI, CPU features and compile settings. Do not persist active
  capabilities or assume executable blobs are portable.
- Early boot, recovery, interrupt paths, and privileged mutation remain
  deterministic; no interpreter or JIT is needed there. Privileged commands
  are requests to a distinct service, which stages or commits by its own
  policy. Native code may speed up deciding what to request, not the authority
  to do it.

## Prototype and pass criteria

1. **Host first:** embed a pinned runtime with one read-only typed command
   (e.g. enumerate a fixture of PCI inventory records), structured filtering,
   and shared script/one-liner/REPL registration. Launch a fixture subprocess
   by explicit argv; verify data containing spaces and shell metacharacters
   arrives unchanged. Keep the reference host adapter independent of the guest.
2. **Make native measurable:** verify compile and actual native entry with
   runtime counters or equivalent instrumentation. Run the same typed transform
   in interpreter and native modes and compare exact results, diagnostics and
   effect records. Separately check cold one-liner latency (including
   initialization and compilation), a warm long-running transform, and an
   I/O-bound worker. Measure CPU time, wall time and peak memory; no claim that
   JIT accelerates commands bottlenecked on disk or subprocess startup.
3. **Test the boundary, not just the happy path:** with a read-only handle, run
   both modes against a denied mutation and assert no fixture state changed.
   Repeat after revoking a handle from a live worker; a successful earlier call
   must not let native code bypass revalidation. Verify a blocked fixture
   operation can be cancelled and a new worker can run afterward. Include a
   64-bit ID round trip above `2^53`, not merely small sample values.
4. **Guest after userspace:** need process isolation, a userspace allocator,
   IPC, a console, and scheduling/cancellation before the interpreter port.
   Make the guest REPL work in interpreter mode before adding executable-page
   allocation and native code. Choose Luau or LuaJIT on measured developer
   ergonomics, workload results, and guest-port cost. There is no scripting
   feature in the M1 UEFI path.

Useful benchmark: a short hardware-query one-liner, a long transform over
the same fixture records with no subprocesses, and an external command with
a structured input adapter. Measure them independently so replacing a row of
forks with in-process calls is not mistaken for improving the JIT itself.
