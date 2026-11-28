#include "trial.h"

static int bytes_set(const uint8_t *id) {
    unsigned bits = 0;
    for (unsigned i = 0; i < TRIAL_ID_BYTES; ++i) bits |= id[i];
    return bits != 0u;
}

static int pair_valid(const struct trial_pair *pair) {
    return pair->generation && bytes_set(pair->build) && bytes_set(pair->state);
}

static int pair_equal(const struct trial_pair *a, const struct trial_pair *b) {
    if (a->generation != b->generation) return 0;
    for (unsigned i = 0; i < TRIAL_ID_BYTES; ++i)
        if (a->build[i] != b->build[i] || a->state[i] != b->state[i]) return 0;
    return 1;
}

/* Copy fields explicitly so the freestanding object needs no libc. */
static void pair_copy(struct trial_pair *out, const struct trial_pair *in) {
    for (unsigned i = 0; i < TRIAL_ID_BYTES; ++i) {
        out->build[i] = in->build[i];
        out->state[i] = in->state[i];
    }
    out->generation = in->generation;
}

static void pair_clear(struct trial_pair *pair) {
    for (unsigned i = 0; i < TRIAL_ID_BYTES; ++i) {
        pair->build[i] = 0;
        pair->state[i] = 0;
    }
    pair->generation = 0;
}

static void selection_copy(struct trial_selection *out, const struct trial_selection *in) {
    pair_copy(&out->confirmed, &in->confirmed);
    pair_copy(&out->candidate, &in->candidate);
    out->attempt = in->attempt;
    out->phase = in->phase;
}

int trial_selection_valid(const struct trial_selection *r) {
    if (!pair_valid(&r->confirmed)) return 0;
    switch (r->phase) {
        case TRIAL_NONE:
            return !r->candidate.generation &&
                   !bytes_set(r->candidate.build) && !bytes_set(r->candidate.state);
        case TRIAL_PENDING:
        case TRIAL_SPENT:
            return r->attempt && pair_valid(&r->candidate) &&
                   !pair_equal(&r->confirmed, &r->candidate);
        default:
            return 0;
    }
}

int trial_stage(const struct trial_selection *r, const struct trial_pair *candidate,
                struct trial_selection *next) {
    if (!trial_selection_valid(r) || r->phase != TRIAL_NONE || r->attempt == UINT64_MAX ||
        !pair_valid(candidate) || pair_equal(&r->confirmed, candidate)) return 0;
    selection_copy(next, r);
    pair_copy(&next->candidate, candidate);
    ++next->attempt;
    next->phase = TRIAL_PENDING;
    return 1;
}

int trial_abandon(const struct trial_selection *r,trial_commit commit,void *ctx) {
    if(!trial_selection_valid(r) || r->phase==TRIAL_NONE || !commit) return 0;
    struct trial_selection next;
    selection_copy(&next,r);
    pair_clear(&next.candidate);
    next.phase=TRIAL_NONE;
    return commit(ctx,&next);
}

enum trial_result trial_boot(const struct trial_selection *r, const struct trial_health *health,
                            trial_commit commit, void *disk, struct trial_pair *boot,
                            uint64_t *attempt) {
    if (!trial_selection_valid(r)) return TRIAL_INVALID;

    pair_copy(boot, &r->confirmed);
    *attempt = 0;
    if (r->phase == TRIAL_NONE) return TRIAL_CONFIRMED;

    struct trial_selection next;
    selection_copy(&next, r);
    if (r->phase == TRIAL_PENDING) {
        next.phase = TRIAL_SPENT;
        if (!commit(disk, &next)) return TRIAL_CONFIRMED;
        pair_copy(boot, &next.candidate);
        *attempt = next.attempt;
        return TRIAL_LAUNCH;
    }

    const int promote = health && health->attempt == r->attempt &&
                        pair_equal(&health->booted, &r->candidate);
    if (promote) pair_copy(&next.confirmed, &r->candidate);
    pair_clear(&next.candidate);
    next.phase = TRIAL_NONE;
    if (!commit(disk, &next) || !promote) return TRIAL_CONFIRMED;
    pair_copy(boot, &next.confirmed);
    return TRIAL_PROMOTED;
}
