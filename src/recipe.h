#ifndef EIDOLON_RECIPE_H
#define EIDOLON_RECIPE_H
#include <stdint.h>
enum {
    FACT_AVX2, FACT_CAPSULE, FACT_M, FACT_COUNT,
    UNKNOWN = 0, ABSENT = 1, FAILED = 2, VERIFIED = 3,
    GROUP_CPU = 1, GROUP_PORTABLE = 2,
    PROFILE_SCALAR = 1, PROFILE_NATIVE = 2,
    RECIPE_KEY_BYTES = 32
};
struct recipe {
    const char *id;
    uint8_t revision, fact, branch, group, value, depends_binding;
};
struct recipe_plan {
    uint8_t cpu, portable;
    uint8_t key[RECIPE_KEY_BYTES];
};
/* Return a changed build profile only if the rule's actual input matches.
 * No I/O, clocks, generation-number dispatch, or platform dependencies. */
int recipe_match(const struct recipe *, const uint8_t facts[FACT_COUNT],
                 unsigned cpu, unsigned portable, struct recipe_plan *);
#endif
