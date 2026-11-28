#ifndef EIDOLON_TXN_H
#define EIDOLON_TXN_H
#include <stdint.h>
typedef struct {
    void *device;
    uint8_t *sector;
    int (*io)(void *, uint32_t, uint64_t);
    unsigned readonly;
} txn_fixture;
enum { TXN_IN = 0, TXN_OUT = 1, TXN_FLUSH = 4 };
/* Temporary two-slot fixture protocol, not a disk format for the OS. */
const char *txn_run(const txn_fixture *disk, unsigned recover_only);
#endif
