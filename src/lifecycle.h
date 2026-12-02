#ifndef EIDOLON_LIFECYCLE_H
#define EIDOLON_LIFECYCLE_H
/* F3 lifecycle vocabulary: one set of state names for things that can
 * become unavailable, be replaced or resume. See docs/lifecycle-states.md.
 *
 * This header is vocabulary, not a framework: subsystems keep their own
 * mechanisms (EidolonFS return codes, broker epochs, reader leases, native
 * receipts, recovery quarantine) and map their outcomes onto these states
 * where they report to a person or to another subsystem. The mappings
 * below are the normative ones and are host-tested. */
#include "efs.h"

/* A name: does it reach an object? */
enum lc_binding { LC_BOUND, LC_DANGLING };
/* Authority held by a session or handle. Stale: issued under an ended
   epoch, generation or mount; only a durable grant can reissue it. */
enum lc_capability { LC_VALID, LC_REVOKED, LC_STALE };
/* A service or device. Unavailable may return; gone will not. */
enum lc_service { LC_AVAILABLE, LC_UNAVAILABLE, LC_RESTARTING, LC_GONE };
/* An operation with a durable outcome. Unknown is resolved by receipt,
   never by guessing; a non-idempotent unknown operation is not retried
   without one. */
enum lc_operation { LC_PENDING, LC_COMMITTED, LC_FAILED, LC_UNKNOWN };

enum lc_receipt { LC_RECEIPT_PRESENT, LC_RECEIPT_CONFLICT, LC_RECEIPT_ABSENT,
                  LC_RECEIPT_RETIRED, LC_RECEIPT_UNREADABLE };
static inline enum lc_operation lc_receipt(enum lc_receipt receipt,int lineage_current) {
    if(receipt==LC_RECEIPT_PRESENT) return LC_COMMITTED;
    if(receipt==LC_RECEIPT_CONFLICT ||
       (receipt==LC_RECEIPT_ABSENT && lineage_current)) return LC_FAILED;
    return LC_UNKNOWN;
}

static inline const char *lc_binding_name(enum lc_binding s) {
    return s==LC_BOUND?"bound":"dangling";
}
static inline const char *lc_capability_name(enum lc_capability s) {
    return s==LC_VALID?"valid":s==LC_REVOKED?"revoked":"stale";
}
static inline const char *lc_service_name(enum lc_service s) {
    return s==LC_AVAILABLE?"available":s==LC_UNAVAILABLE?"unavailable":
           s==LC_RESTARTING?"restarting":"gone";
}
static inline const char *lc_operation_name(enum lc_operation s) {
    return s==LC_PENDING?"pending":s==LC_COMMITTED?"committed":s==LC_FAILED?"failed":"unknown";
}

/* A path lookup in a view. Only EFS_MISSING means the name reaches
   nothing; other failures say nothing about the binding. */
static inline int lc_binding_from_efs(efs_rc rc,enum lc_binding *out) {
    if(rc==EFS_OK) { *out=LC_BOUND; return 1; }
    if(rc==EFS_MISSING) { *out=LC_DANGLING; return 1; }
    return 0;
}
/* A held reference used through EidolonFS: a lease serial, a file target
   or a retained version. EFS_STALE (ended mount, generation or binding) is
   stale; EFS_DENIED is a refusal of this use, i.e. revoked authority. */
static inline enum lc_capability lc_capability_from_efs(efs_rc rc) {
    return rc==EFS_OK?LC_VALID:rc==EFS_DENIED?LC_REVOKED:LC_STALE;
}
/* The volume as a service: writable and fenced, quarantined read-only
   (writes may return once the survivor is accepted), or not mounted. */
static inline enum lc_service lc_volume(const efs *f) {
    if(!f->ready) return LC_UNAVAILABLE;
    if(f->quarantine) return LC_RESTARTING;
    return LC_AVAILABLE;
}
/* The outcome of an EidolonFS commit as its caller sees it. Once a commit
   has started writing, a failure makes the mount demand a remount and the
   publication is uncertain: resolve it by generation or receipt. Refusals
   before any write changed nothing. */
static inline enum lc_operation lc_commit(efs_rc rc,const efs_diag *diag) {
    if(rc==EFS_OK) return LC_COMMITTED;
    return diag->must_remount?LC_UNKNOWN:LC_FAILED;
}
#endif
