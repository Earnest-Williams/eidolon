#ifndef EIDOLON_TRIAL_H
#define EIDOLON_TRIAL_H

#include <stdint.h>

enum { TRIAL_ID_BYTES = 32 };
enum trial_phase { TRIAL_NONE, TRIAL_PENDING, TRIAL_SPENT };
enum trial_result { TRIAL_INVALID, TRIAL_CONFIRMED, TRIAL_LAUNCH, TRIAL_PROMOTED };

struct trial_pair {
    uint8_t build[TRIAL_ID_BYTES];
    uint64_t generation;
    uint8_t state[TRIAL_ID_BYTES];
};

struct trial_selection {
    struct trial_pair confirmed;
    struct trial_pair candidate;
    uint64_t attempt; /* High-water mark, including in TRIAL_NONE. */
    enum trial_phase phase;
};

struct trial_health {
    uint64_t attempt;
    struct trial_pair booted;
};

/* Commit the entire selection record atomically and durably. A false return
 * (including uncertain durability) never licenses launching a trial. */
typedef int (*trial_commit)(void *, const struct trial_selection *);

/* Validate a decoded journal record without changing it. */
int trial_selection_valid(const struct trial_selection *);

/* Prepare a new selection to persist before it can be presented to trial_boot.
 * `next` can alias `current`, but `candidate` must not alias either record. */
int trial_stage(const struct trial_selection *current, const struct trial_pair *candidate,
                struct trial_selection *next);

/* Invalid candidate material may be abandoned without launching it.
 * Keep the monotonic attempt high-water mark and confirmed pair. */
int trial_abandon(const struct trial_selection *,trial_commit,void *);

/* Derive the exact expected pair and boot attempt. Caller authenticates the
 * image/data and health record, and must report actual runtime identities.
 * An invalid selection does not write outputs or fall back speculatively. */
enum trial_result trial_boot(const struct trial_selection *record, const struct trial_health *health,
                             trial_commit commit, void *disk, struct trial_pair *boot,
                             uint64_t *attempt);
#endif
