#ifndef EID_GUEST_ABI
#define EID_GUEST_ABI
#include "../shell/eid_ipc.h"
#define GU_CODE UINT64_C(0x100200000)
#define GU_MAIL UINT64_C(0x100204000)
#define GU_STACK UINT64_C(0x100209000)
#define GU_STACK_END UINT64_C(0x10020d000)
#define GU_THREAD_BASE UINT64_C(0x100340000)
#define GU_THREAD_STRIDE UINT64_C(0x20000)
enum { GU_EXTRA_THREADS=6, GU_THREAD_MAIL_PAGES=2, GU_THREAD_STACK_FIRST=3, GU_THREAD_STACK_PAGES=16 };
enum { GU_SERVICE=1, GU_LINE, GU_OUTPUT, GU_EXIT, GU_BUDGET, GU_HEALTH_INIT, GU_PASTE_LINE };
/* GU_CLOCK (RDI = GU_CLOCK_*) writes a gu_time to the mailbox; GU_RANDOM
   (RDI = byte count, at most GU_RANDOM_MAX) writes that many conditioned
   entropy bytes. Both return 1, or 0 when the source is unavailable or
   the caller is a package health check, which must not depend on time or
   chance. */
enum { GU_CLOCK=8, GU_RANDOM, GU_KEY, GU_CAP_READ };
/* GU_PUBLISH asks the controller to publish the worker's sealed draft. The
   resident pauses the worker, asks the person at the console, and publishes
   only on their answer; the worker cannot answer for them. Returns 1 when a
   new generation was published, else 0. The worker keeps running either way,
   with a fresh storage session after a publication. */
enum { GU_PUBLISH=12, GU_SPAWN, GU_CHILD_WAIT, GU_CHILD_END, GU_CHILD_CLOSE, GU_VM_MAP_REQUIRED, GU_THREAD_START, GU_THREAD_EXIT };
/* Directory grants (a launched program's GU_CAP_DIR_READ handle). The
   mailbox's q.bytes and q.n carry a path relative to the granted
   directory: canonical components separated by '/', no "." or "..".
   GU_DIR_ENTRY (RDI = directory handle, RSI = index) writes the index-th
   entry directly inside that path (n = 0: the granted directory itself)
   as a gu_dir_entry and returns 1, or returns 0 past the last entry or
   on refusal. GU_DIR_OPEN (RDI = directory handle) opens the file at
   that path for reading and returns a new file handle, or 0; the file's
   bytes are pinned when it is opened. GU_CAP_CLOSE (RDI = file handle)
   releases a file handle and returns 1, or 0. Handles are never reused
   within a launch.
   GU_CAP_WRITE (RDI = write handle, RSI = offset, RDX = GU_WRITE_*) stages
   the mailbox's q.n bytes as the launch's one proposed edit: the whole new
   contents (GU_WRITE_REPLACE) or bytes at an offset (GU_WRITE_AT). A later
   write replaces the staged edit, except GU_WRITE_APPEND, which adds the
   bytes to a staged replacement (and starts one when none is staged): a
   foreground launch's replacement may grow to its admitted draft limit.
   Refusal preserves the previously staged bytes. Nothing is
   published: at a normal exit
   the edit is sealed and offered to the controller, which commits or
   discards it; any other end discards it. Returns 1, or 0 on refusal. */
enum { GU_DIR_ENTRY=20, GU_DIR_OPEN, GU_CAP_CLOSE, GU_CAP_WRITE };
enum { GU_CLOCK_MONOTONIC, GU_CLOCK_WALL, GU_RANDOM_MAX=64 };
typedef struct { int64_t seconds; uint32_t nanoseconds; } gu_time;
/* GU_KEY (RDI = GU_KEY_*): CAPTURE (RSI 1 on, 0 off) returns 1 when a
   keyboard is present; NEXT (RSI = milliseconds to wait, at most
   GU_KEY_WAIT_MAX) returns 1 with a gu_key in the mailbox, or 0 when no
   key arrived; LAYOUT returns 0 for US and 1 for UK. Capture ends when the
   session does. Health checks get 0 from all three. */
enum { GU_KEY_CAPTURE, GU_KEY_NEXT, GU_KEY_LAYOUT, GU_KEY_WAIT_MAX=60000 };
typedef struct {
    uint16_t key;
    uint8_t down, mods, text_len, text[4];
    char name[15];
} gu_key;
enum { GU_LINE_BYTES=256, GU_CONSOLE_BYTES=73728, GU_SOFT_TICKS=22500000 };
/* GU_LINE, GU_PASTE_LINE and B_LINE: capacity is overflow; capacity+1
   is unsupported input, already diagnosed by the resident reader. */
#define GU_LINE_REJECTED(capacity) ((capacity)+1u)
/* GU_LINE takes a bounded prompt ID in RDI. The kernel owns prompt output. */
enum { GU_PROMPT_C, GU_PROMPT_NATIVE_LUAU, GU_PROMPT_CONTINUE,
       GU_PROMPT_NATIVE_VM, GU_PROMPT_NATIVE_PROBE, GU_PROMPT_GLIBC,
       GU_PROMPT_EDITOR, GU_PROMPT_EDITOR_TEXT };
typedef struct { char package[17], expression[GU_LINE_BYTES]; } gu_health;
typedef union { ei_request q; ei_reply a; gu_health health; } gu_mail;
#endif
