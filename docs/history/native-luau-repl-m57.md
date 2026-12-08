# M57: Stateful native Luau shell

The `guest-native-source` profile now opens one interpreter per `eid`
session. Separate inputs share globals and closures; locals remain local to
their chunk. Input accepts bare expressions, statements and multiple return
values. If the compiler expects more source at end of input, the prompt
changes to `...> `. Use `:cancel` to discard pending text or `:eval SOURCE`
to compile one complete statement chunk without expression or multiline
handling. `:run PATH` reads only scoped, published source and evaluates it in
the current session. `:reset` resets Luau state, not the storage transaction
or the session's publication eligibility. `:quit` ends the session.

The shell exposes `fs.begin`, `fs.read`, `fs.stat`, `fs.mkdir`, `fs.write`,
`fs.write_at`, `fs.seal`, `fs.discard`, and `fs.generation`. File operations
still use the existing scoped controller interface. `write` replaces a file
with at most 4 KiB; use successive `write_at` calls to assemble bigger files.
A sealed draft is not durable until the resident controller explicitly
commits. `:run` cannot execute a draft even though `fs.read` may read it.

The worker still runs entirely in ring 3 with no Linux personality or JIT.
It keeps the Luau standard tables and filesystem API read-only and uses a
mutable child environment without immutable-import assumptions. Compilation,
loading and interpretation use the same native profile as M56. Calls into
Luau for executing a chunk and rendering results are protected; output has
a per-input quota with room left for diagnostics and the next prompt.
A compile error, uncaught runtime error, deadline or output-budget failure
keeps a sealed draft from being published. Catching a deadline or output
error in Luau, or resetting the VM, does not restore eligibility.

Run `make OUT=build-m57 MACHINE=pc-q35-7.2 check-guest-native-source` with
QEMU and OVMF configured. See
[test evidence](../../evidence/m57-native-repl/verification.txt) for both NVMe
sector profiles and the compiler regressions. This is the native interactive
and storage shell, not yet the native package loader or checked activation
workflow. No physical hardware was tested.
