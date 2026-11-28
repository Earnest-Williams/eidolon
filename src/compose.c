#include "compose.h"

void compose_note(compose_plan *plan, const pci_cell *cell) {
    if (cell) plan->optional |= cell->requirement;
}

/* Canonical v1 wire record. The three core requirements are always present;
 * optional identifiers are emitted once and in lexical order. This is a
 * recipe selection, not a claim that any artifact has been built or verified. */
void compose_emit(const compose_plan *plan, void (*write)(const char *)) {
    write("EIDOLON_BUILD_PLAN {\"cells\":[\"kernel-core-x64-v1\","
          "\"pci-mech1-discovery-v1\",\"seed-uefi-x64-v1\"");
    if (plan->optional & CELL_REQUIRE_VIRTIO_BLK_MODERN) {
        write(",\""); write(VIRTIO_BLK_MODERN_ID); write("\"");
    }
    write("],\"profile\":\"q35-x86_64-v1\",\"schema\":1}\n");
}
