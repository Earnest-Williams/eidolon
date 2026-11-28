#include "trial.h"

#include <assert.h>
#include <stdio.h>

enum fault { OK, FAIL_BEFORE_WRITE, LOSE_ACK };
struct fixture { struct trial_selection durable; enum fault fault; unsigned writes; };

static int commit(void *opaque, const struct trial_selection *record) {
    struct fixture *f = opaque;
    ++f->writes;
    if (f->fault == FAIL_BEFORE_WRITE) return 0;
    f->durable = *record;
    return f->fault != LOSE_ACK;
}

static const struct trial_pair old = { .build = {1}, .generation = 7, .state = {11} };
static const struct trial_pair newer = { .build = {2}, .generation = 9, .state = {21} };

static struct fixture fresh(void) {
    return (struct fixture){ .durable.confirmed = old };
}

static void stage(struct fixture *f) {
    assert(trial_stage(&f->durable, &newer, &f->durable));
}

static void boot(struct fixture *f, const struct trial_health *health, enum trial_result result,
                 const struct trial_pair *expected, uint64_t expected_attempt) {
    struct trial_pair selected = {0};
    uint64_t attempt = 0;
    /* Each simulated reboot reads its own immutable copy of the persisted record. */
    const struct trial_selection record = f->durable;
    assert(trial_boot(&record, health, commit, f, &selected, &attempt) == result);
    assert(selected.build[0] == expected->build[0]);
    assert(selected.generation == expected->generation);
    assert(selected.state[0] == expected->state[0]);
    assert(attempt == expected_attempt);
}

int main(void) {
    struct fixture f = fresh();
    boot(&f, 0, TRIAL_CONFIRMED, &old, 0);
    assert(f.writes == 0);
    stage(&f);
    struct trial_health previous = { .attempt = 1, .booted = newer };
    boot(&f, &previous, TRIAL_LAUNCH, &newer, 1); /* Pending never reads health. */
    assert(f.durable.phase == TRIAL_SPENT);
    boot(&f, 0, TRIAL_CONFIRMED, &old, 0);
    assert(f.durable.phase == TRIAL_NONE && f.durable.attempt == 1);
    stage(&f);
    boot(&f, &previous, TRIAL_LAUNCH, &newer, 2);
    boot(&f, &previous, TRIAL_CONFIRMED, &old, 0);
    assert(f.durable.phase == TRIAL_NONE && f.durable.attempt == 2);

    for (unsigned mismatch = 0; mismatch < 3; ++mismatch) {
        stage(&f);
        const uint64_t attempt = 3 + mismatch;
        boot(&f, 0, TRIAL_LAUNCH, &newer, attempt);
        struct trial_health wrong = { .attempt = attempt, .booted = newer };
        if (mismatch == 0) wrong.booted.build[31] ^= 1;
        if (mismatch == 1) wrong.booted.generation ^= 1;
        if (mismatch == 2) wrong.booted.state[31] ^= 1;
        boot(&f, &wrong, TRIAL_CONFIRMED, &old, 0);
    }

    stage(&f);
    boot(&f, 0, TRIAL_LAUNCH, &newer, 6);
    const struct trial_health current = { .attempt = 6, .booted = newer };
    f.fault = FAIL_BEFORE_WRITE;
    boot(&f, &current, TRIAL_CONFIRMED, &old, 0); /* No promotion without commit. */
    f.fault = OK;
    boot(&f, &current, TRIAL_PROMOTED, &newer, 0);
    boot(&f, 0, TRIAL_CONFIRMED, &newer, 0);

    f = fresh();
    stage(&f);
    f.fault = FAIL_BEFORE_WRITE;
    boot(&f, 0, TRIAL_CONFIRMED, &old, 0);
    assert(f.durable.phase == TRIAL_PENDING);
    f.fault = LOSE_ACK;
    boot(&f, 0, TRIAL_CONFIRMED, &old, 0);
    assert(f.durable.phase == TRIAL_SPENT);
    f.fault = OK;
    boot(&f, 0, TRIAL_CONFIRMED, &old, 0);
    assert(f.durable.phase == TRIAL_NONE && f.durable.attempt == 1);

    f.durable.attempt = UINT64_MAX;
    assert(!trial_stage(&f.durable, &newer, &f.durable));
    f.durable.phase = TRIAL_SPENT; /* A spent record with no pair is malformed. */
    const struct trial_pair zero = {0};
    boot(&f, 0, TRIAL_INVALID, &zero, 0);
    puts("trial policy: attempts, stale health, pair mismatch, durable promotion, lost ack, overflow PASS");
    return 0;
}
