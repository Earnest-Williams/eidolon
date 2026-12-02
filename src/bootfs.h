#ifndef EIDOLON_BOOTFS_H
#define EIDOLON_BOOTFS_H
#include "efs.h"
#include "trial_wire.h"
enum { BOOTFS_CAPSULE=4096, BOOTFS_ONCE=36 };
enum { BOOTFS_FAIL_HEALTH=1, BOOTFS_CUT_PIN=2, BOOTFS_WRONG_ROOT=3,
       BOOTFS_WRONG_UUID=4, BOOTFS_CUT_PENDING=5, BOOTFS_TORN_PENDING=6,
       BOOTFS_WRONG_CAPSULE=7, BOOTFS_CUT_ARCHIVE=8, BOOTFS_CUT_ARM=9 };
#define BOOTFS_PATH "/system/boot.eidb"
struct bootfs_binding { efs_pin pin; uint8_t hash[32]; uint32_t bytes; };
int bootfs_decode(const uint8_t *,struct bootfs_binding *);
void bootfs_encode(uint8_t *,uint64_t,const struct bootfs_binding *);
int bootfs_verify(efs *,const struct bootfs_binding *,uint8_t *);
void bootfs_run(const txn_fixture *,efs_device,const uint8_t [16],const struct trial_options *);
#endif
