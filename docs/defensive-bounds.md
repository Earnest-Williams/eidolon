# Defensive bounds

These checks guard against malformed firmware, devices or on-disk data, and
against later code changes that break an assumption. None of them can be
triggered by inputs the current builds accept. Each one fails closed: the
input is refused or the operation reports an error. Without the check, the
code would read or write past a buffer.

| Where | Assumption | Check |
| --- | --- | --- |
| `src/kernel.c` boot handoff | Every walk of the UEFI memory map steps by `descriptor_bytes` and reads a whole descriptor. | Kernel entry refuses a stride shorter than a UEFI descriptor, an empty map, or a map that is not a whole number of descriptors. The kernel's own count, the framebuffer check and the guest's MMIO range check all run after this. `seed.c` checks the same before exiting boot services. |
| `src/nvme.c` `crash_reset` | The admin queues need at least two entries. | Refuses CAP.MQES = 0, as `queue_up` does. |
| `src/nvme.c` `nvme_fixture` | `native_ctrl` and the mounted volume stay valid for the rest of the boot. | On native console images both are static, not locals in `nvme_fixture`'s frame. |
| `src/ioapic.c` `ioapic_route` | A redirection register index fits in 8 bits. | Refuses entries from 120 up (`IOAPIC_MAX_ROUTES`), even when the version register advertises more. |
| `src/generations.c` `locate_profile` | The image is at least as long as the profile. | Refused locally instead of relying on callers. |
| `src/efs.c` `load_tree` | An aliased object already has an earlier binding in the same tree. | The scan is bounded by the bindings loaded so far; otherwise `EFS_FORMAT`. |
| `src/efs.c` `efs_entry`, remove, link | Every binding names a loaded object. | A missing object returns 0 or `EFS_STATE`, instead of reading one entry past the object table. |
| `src/efs.c` draft fill | The free-page count was checked first. | The loop stops at `EFS_DIRTY_PAGES`; any bytes left over return `EFS_STATE`. |
| `src/efs.c`, `src/efs_service.c` `within` | Scopes are absolute paths. | An empty root is never read past its terminator. |
| `src/efs_worker.c` `ew_dispatch` | The service has a mounted disk. | An unbound service answers `ES_STATE`. |
| `src/settings.c` `settings_unloaded` | A newer build's unloaded lines always fit the rewrite buffer. | "Does not fit" returns `SETTINGS_UNKNOWN_OVERFLOW`, distinct from "none", and both rewrite paths refuse with `too-large` instead of dropping the lines. |
| `src/trial_selector.c` journal commit | A journal write the selector cannot make is visible in the boot log. | Read-only media, an exhausted sequence and I/O failures each print `EIDOLON_TRIAL_COMMIT_FAILED reason=…` before the confirmed-pair fallback. |
| `src/settings.c` `setting_format` | Enum values lie between `min` and `max`. | Both bounds are checked before indexing the name table. |
| `guest/native_luau.cpp` `memory_line` | The `EIDOLON_MEM` line fits its buffer. | The buffer is sized at compile time from the label table, at full `size_t` width. `static_assert`s require exactly one value per label and bound the arena name. |
| `guest/native_luau.cpp` `Eval` | Source handed to the expression form fits the prefixed buffer. | Longer source skips the `return` prefix and compiles as statements. |

`check_ioapic` covers the I/O APIC bound. The EFS, worker, settings and
lifecycle host checks run every changed EFS and settings path. Every EFI
variant builds with `-Werror`.

## Reviewed and left unchanged

- The entropy adaptive proportion test resets its count at every 512-byte
  window (`src/entropy.c`, when `apt_seen` wraps to 0).
- In `shell/eid.c`, `serve()`'s `--i` after an interrupted `poll` is undone
  by the loop increment, so interrupts do not consume the request budget.
- For full- and low-speed USB, the xHCI endpoint interval is measured in
  125 µs units. `log2(bInterval × 8)` is the specified conversion: 8 ms
  for a 10 ms keyboard.
- `realloc(p, 0)` in the native allocator frees `p` and returns NULL. A
  failed growth keeps the old block.
- Ctrl+Space, Ctrl+@ and Ctrl+2 type NUL, as on a terminal (`check_keyboard`
  asserts it). The line editor shows any unsupported byte as highlighted
  hex, refuses the line at Enter with its position, and Backspace removes
  it. That is the documented editor contract in
  [the console checkpoint](native-console-display-checkpoint.md), so these
  chords are not special-cased.
