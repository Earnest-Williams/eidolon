# Named native sandbox launch settings

The trusted Eidolon controller can save and select independent profiles
for ordinary native Luau worker launches:

```text
set sandbox author keyboard.layout uk
set sandbox review keyboard.layout us
settings sandbox author
eid author
eid review
unset sandbox author keyboard.layout
```

Profile names contain 1–24 lowercase ASCII letters or digits, with
optional interior hyphens. The controller reads the chosen profile
before each launch. A profile name is **not** a worker ID, durable
sandbox identity, filesystem path, or capability. Two launches with
the same name share settings, not execution state, memory, or grants.
Selecting a profile does not expand the worker's existing `/work` scope
or let it edit settings. The unqualified `eid`, file-capability sessions,
and package-health workers do not select a profile.

For this slice, only `keyboard.layout` can be set in a profile. Its
effective value is the nearest explicit profile, system, or built-in
default value. The effective value governs both the line editor's
keyboard translation and the value reported by Luau
`keyboard.layout()`. The controller's layout is restored on exit.
`set keyboard.layout_locked on` masks all profile overrides and refuses
profile edits of that key until the lock is turned off or unset. The
lock is a system setting and survives reboot.

Each profile stores explicit values in a separate EidolonFS file
`/system/sandbox.NAME`. Updates use the same controller storage fences
and copy-on-write publication as system settings. Unsetting an already
inherited value does not create a profile or publish anything, unless
the profile holds a line for that key this build cannot read (for example
a newer build's value), which the unset removes. A
rewrite keeps the profile lines this build does not load, including a
key that a newer build may scope to profiles but this build does not,
unless the edit supersedes them (the same key, or a key it now writes).
An unreadable profile cannot be overwritten implicitly and falls back to
the system layout.
An unreadable system store also suppresses profile overrides, since
it might contain a lock. A malformed or out-of-scope stored setting
never enables another capability. Successful edits are logged with
the profile, effective value, controller actor and generation.

The host and Q35 regressions cover scope refusal, precedence, isolated
profiles, boot persistence, publication fencing, and delivery of keys
in the selected layout. This is not a general sandbox policy API: named
CoW working copies, document settings, durable sandbox identities, and
delegating settings changes to workers remain separate work.
