#ifndef EIDOLON_BLOCK_H
#define EIDOLON_BLOCK_H
#include "pci.h"

/* Invoke only in dedicated QEMU integration images, never in normal boot. */
struct trial_options;
void block_fixture_test(const pci_function *function, unsigned mode, const struct trial_options *);
#endif
