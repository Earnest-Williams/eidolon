#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "recipe.h"

int main(void) {
    const struct recipe absent = {"xor-dispatch",1,FACT_AVX2,ABSENT,GROUP_CPU,1,0};
    const struct recipe failed = {"xor-dispatch",1,FACT_AVX2,FAILED,GROUP_CPU,1,0};
    const struct recipe capsule = {"portable-console",1,FACT_CAPSULE,VERIFIED,GROUP_PORTABLE,1,1};
    uint8_t facts[FACT_COUNT] = {UNKNOWN, UNKNOWN, UNKNOWN};
    struct recipe_plan a, b;
    assert(!recipe_match(&absent, facts, 0, 0, &a));
    assert(!recipe_match(&failed, facts, 0, 0, &a));
    facts[FACT_AVX2] = ABSENT;
    assert(recipe_match(&absent, facts, 0, 0, &a) && a.cpu == 1 && a.portable == 0);
    assert(!recipe_match(&absent, facts, 1, 0, &b));
    facts[FACT_AVX2] = FAILED;
    assert(!recipe_match(&absent, facts, 0, 0, &b));
    assert(recipe_match(&failed, facts, 0, 0, &b) && memcmp(a.key,b.key,sizeof(a.key)));
    facts[FACT_CAPSULE] = VERIFIED;
    assert(!recipe_match(&capsule, facts, 0, 0, &a));
    assert(recipe_match(&capsule, facts, 1, 0, &a) && a.cpu == 1 && a.portable == 1);
    facts[FACT_M] = VERIFIED;
    assert(recipe_match(&capsule, facts, 1, 0, &b) && !memcmp(a.key,b.key,sizeof(a.key)));
    assert(recipe_match(&capsule, facts, 2, 0, &b) && memcmp(a.key,b.key,sizeof(a.key)));
    assert(!recipe_match(&capsule, facts, 2, 1, &b));
    struct recipe next = capsule;
    ++next.revision;
    assert(recipe_match(&next, facts, 1, 0, &b) && memcmp(a.key,b.key,sizeof(a.key)));
    puts("recipe matcher: unknown/absent/failed, same-profile no-op, scoped facts and revision OK");
    return 0;
}
