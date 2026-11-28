#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "compose.h"

static char rendered[256];
static size_t used;

static void capture(const char *piece) {
    assert(strlen(piece) + used < sizeof(rendered));
    used += strlen(strcpy(rendered + used, piece));
}
static void verify(const compose_plan *plan, const char *expected) {
    used = 0;
    compose_emit(plan, capture);
    assert(strcmp(rendered, expected) == 0);
}
int main(void) {
    const pci_cell block = { .requirement = CELL_REQUIRE_VIRTIO_BLK_MODERN };
    compose_plan plan = {0};
    compose_note(&plan, NULL);
    verify(&plan, "EIDOLON_BUILD_PLAN {\"cells\":[\"kernel-core-x64-v1\","
           "\"pci-mech1-discovery-v1\",\"seed-uefi-x64-v1\"],\"profile\":\"q35-x86_64-v1\",\"schema\":1}\n");
    compose_note(&plan, &block);
    compose_note(&plan, NULL);
    compose_note(&plan, &block);
    verify(&plan, "EIDOLON_BUILD_PLAN {\"cells\":[\"kernel-core-x64-v1\","
           "\"pci-mech1-discovery-v1\",\"seed-uefi-x64-v1\","
           "\"virtio-blk-pci-modern-probe-v1\"],\"profile\":\"q35-x86_64-v1\",\"schema\":1}\n");
    puts("composition: canonical output, base-only, optional selection and deduplication PASS");
    return 0;
}
