#ifndef EIDOLON_TRIAL_WIRE_H
#define EIDOLON_TRIAL_WIRE_H

#include "trial.h"
#include "hash.h"
#include "txn.h"

enum {
    TW_SECTOR = 512, TW_SECTORS = 2048, TW_JOURNAL = 32, TW_HEALTH = 34,
    TW_CONFIG = 1, TW_WATCHDOG_CONFIG = 16, TW_STATE = 40, TW_IMAGE = 64, TW_IMAGE_SECTORS = 128
};
#if defined(EIDOLON_BOOTFS)
#define TW_TAG "EIDOLON_M36_BOOTFS"
#elif defined(EIDOLON_OBJECT_BOOT)
#define TW_TAG "EIDOLON_M33_OBJECT_BOOT"
#elif defined(EIDOLON_NATIVE_XOR)
#define TW_TAG "EIDOLON_M24_NATIVE_XOR"
#elif defined(EIDOLON_RECIPE_BOOT)
#define TW_TAG "EIDOLON_M23_RECIPE_BOOT"
#elif defined(EIDOLON_GENERATIONS)
#define TW_TAG "EIDOLON_M22_GENERATIONS"
#else
#define TW_TAG "EIDOLON_M5_BOOT_TRIAL"
#endif
#define TW_OPTIONS_MAGIC UINT64_C(0x4549444f4c4f4e35)

enum { TW_WATCHDOG_HEALTHY = 1, TW_WATCHDOG_EARLY_HANG = 2 };

struct trial_options {
    uint64_t magic, attempt, slot, watchdog_mode;
    struct trial_pair pair;
};

uint64_t tw_read64(const uint8_t *);
uint32_t tw_read32(const uint8_t *);
int tw_bytes_equal(const uint8_t *, const uint8_t *, unsigned);
int tw_tagged(const uint8_t *);
int tw_load_record(const uint8_t *, unsigned, uint64_t *, struct trial_selection *);
void tw_store_record(uint8_t *, uint64_t, const struct trial_selection *);
int tw_load_health(const uint8_t *, struct trial_health *);
void tw_store_health(uint8_t *, uint64_t, const struct trial_pair *);
void generation_run(const txn_fixture *, const struct trial_options *);
void tw_kernel(const txn_fixture *, unsigned, const struct trial_options *);
#endif
