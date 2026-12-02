#ifndef EIDOLON_CRASH_POLICY_H
#define EIDOLON_CRASH_POLICY_H
/* What the next boot does with the crash area (M101). The dump is erased
 * only once it is safely imported, or when it is proven not to be a dump
 * (a header without the magic or failing its CRC, a size out of range, or
 * a payload failing its CRC). A read error or a refused import keeps it
 * for the next boot. Pure and host-tested. */
enum crash_state { CRASH_EMPTY, CRASH_UNREADABLE, CRASH_CORRUPT, CRASH_IMPORT_REFUSED,
                   CRASH_IMPORTED };
typedef struct {
    unsigned header_read, header_blank, header_valid, payload_read, payload_valid, imported;
} crash_facts;
static inline enum crash_state crash_assess(const crash_facts *f) {
    if(!f->header_read) return CRASH_UNREADABLE;
    if(f->header_blank) return CRASH_EMPTY;
    if(!f->header_valid) return CRASH_CORRUPT;
    if(!f->payload_read) return CRASH_UNREADABLE;
    if(!f->payload_valid) return CRASH_CORRUPT;
    return f->imported?CRASH_IMPORTED:CRASH_IMPORT_REFUSED;
}
static inline int crash_clear(enum crash_state s) {
    return s==CRASH_IMPORTED || s==CRASH_CORRUPT;
}
static inline const char *crash_state_name(enum crash_state s) {
    static const char *const names[]={"empty","unreadable","discarded","import-refused","imported"};
    return names[s];
}
#endif
