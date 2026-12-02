#ifndef EIDOLON_LOG_H
#define EIDOLON_LOG_H
#include <stddef.h>
#include <stdint.h>

/* Structured kernel log: a fixed ring of entries, each with a sequence
 * number, monotonic and wall time, subsystem, level and one line of text.
 * Writers never block and never fail; when the ring is full the oldest
 * entry is overwritten and the loss is visible as a gap in sequence
 * numbers. Single CPU, no locking: callers must not log from interrupt
 * context while another entry is open.
 *
 * Text is captured a byte at a time, so existing code that prints a
 * status line can be wrapped in log_begin/log_end without rewriting it;
 * the kernel diverts those bytes here, and a sink renders each committed
 * entry to the serial line and the screen.
 * Each newline ends one entry; carriage returns are dropped; other
 * control bytes are stored as '?'. A line longer than LOG_TEXT is cut and
 * marked truncated. */
enum { LOG_ENTRIES=256, LOG_TEXT=240 };
enum log_level { LOG_DEBUG, LOG_INFO, LOG_WARN, LOG_ERROR };
enum log_subsystem { LOG_KERNEL, LOG_CLOCK, LOG_ENTROPY, LOG_STORAGE, LOG_RECEIPTS,
                     LOG_CONSOLE, LOG_KEYBOARD, LOG_DISPLAY, LOG_LOG, LOG_SUBSYSTEMS };
enum { LOG_TRUNCATED=1 };
typedef struct {
    uint64_t seq, mono_ns, wall_ns; /* wall_ns 0 = unknown */
    uint8_t subsystem, level, flags, len;
    char text[LOG_TEXT];
} log_entry;
typedef uint64_t (*log_clock)(void *);
/* Called with each entry as it is committed: the log is the source and
   outputs such as the serial line and the screen are its consumers. */
typedef void (*log_sink)(const log_entry *,void *);
typedef struct {
    log_entry ring[LOG_ENTRIES];
    uint64_t next;          /* sequence number of the next entry; first is 1 */
    log_clock mono, wall;
    void *clock_ctx;
    unsigned depth;         /* nested log_begin calls share the open entry */
    log_entry open;
    unsigned open_used;
    log_sink sink;
    void *sink_ctx;
} log_state;

void log_init(log_state *,log_clock mono,log_clock wall,void *ctx);
void log_set_sink(log_state *,log_sink,void *ctx);
void log_begin(log_state *,unsigned subsystem,unsigned level);
void log_byte(log_state *,uint8_t);
void log_end(log_state *);
/* Convenience: one complete entry. */
void log_text(log_state *,unsigned subsystem,unsigned level,const char *);
/* The entry with this sequence number, or null if overwritten or unused. */
const log_entry *log_get(const log_state *,uint64_t seq);
uint64_t log_first(const log_state *);
const char *log_subsystem_name(unsigned);
const char *log_level_name(unsigned);

/* Persisted form: one text line per entry,
 *   boot=<16 hex> seq=<n> mono=<s.nnnnnnnnn> wall=<ISO 8601 UTC|unknown> <subsystem>.<level> <text>
 * Format one entry into out (at most cap bytes, including the newline).
 * Returns the length, or 0 if it does not fit. */
size_t log_format(const log_entry *,uint64_t boot,char *out,size_t cap);
/* Bounded retention: append lines to a previous log (old, n bytes) and
 * keep only the newest whole lines that fit in cap bytes. Lines are
 * appended for entries with seq > after. Writes the result to out (cap
 * bytes; may not overlap old) and returns its length; *last receives the
 * last sequence number appended (or after, if none). */
size_t log_persist(const char *old,size_t n,const log_state *,uint64_t after,uint64_t boot,
                   char *out,size_t cap,uint64_t *last);
#endif
