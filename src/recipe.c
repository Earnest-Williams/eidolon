#include "recipe.h"
#include "hash.h"

int recipe_match(const struct recipe *r, const uint8_t facts[FACT_COUNT],
                 unsigned cpu, unsigned portable, struct recipe_plan *p) {
    if (!r || !facts || !p || r->fact >= FACT_COUNT || facts[r->fact] != r->branch ||
        (r->depends_binding && !cpu)) return 0;
    const unsigned desired_cpu = r->group == GROUP_CPU ? r->value : cpu;
    const unsigned desired_portable = r->group == GROUP_PORTABLE ? r->value : portable;
    if (desired_cpu == cpu && desired_portable == portable) return 0;
    uint8_t wire[40];
    volatile uint8_t *out = wire;
    for (unsigned j = 0; j < sizeof(wire); ++j) out[j] = 0;
    wire[0] = 1; /* Key schema, independent of image and generation. */
    wire[1] = r->revision;
    wire[2] = r->fact;
    wire[3] = facts[r->fact];
    wire[4] = r->group;
    wire[5] = r->value;
    wire[6] = r->depends_binding ? (uint8_t)cpu : 0;
    unsigned i = 0;
    for (; r->id[i]; ++i) {
        if (i >= 24) return 0;
        wire[8+i] = (uint8_t)r->id[i];
    }
    p->cpu = (uint8_t)desired_cpu;
    p->portable = (uint8_t)desired_portable;
    tw_hash(wire, sizeof(wire), p->key);
    return 1;
}
