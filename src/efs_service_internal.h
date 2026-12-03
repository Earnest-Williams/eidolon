#ifndef EFS_SERVICE_INTERNAL_H
#define EFS_SERVICE_INTERNAL_H
#include "efs.h"
#include "efs_service.h"
enum { ES_SESSIONS=4, ES_HANDLES=32 };
typedef struct {
    uint64_t owner;
    unsigned flags;
    char scope[EFS_PATH];
} es_session;
typedef struct {
    uint64_t token, owner, parent, generation, mount_serial;
    unsigned kind, flags;
    uint8_t lineage[16];
    char path[EFS_PATH];
} es_slot;
struct efs_service {
    efs *disk;
    uint64_t issued, writer, stream;
    es_session sessions[ES_SESSIONS];
    es_slot slots[ES_HANDLES];
};
/* Zero-initialize service storage once. Rebind retires every handle and session,
 * but preserves the token sequence. Use only on a serially dispatched service.
 * A live service writer owns the mount's single draft until it publishes,
 * aborts, or its mount serial ends. A resident must not discard that draft
 * and begin a different one behind the service on the same mount. */
void es_bind(efs_service *,efs *);
int es_grant(efs_service *,uint64_t,const char *,unsigned);
void es_disconnect(efs_service *,uint64_t);
int es_transaction_lineage(efs_service *,uint64_t,es_transaction,uint8_t [16]);
int es_transaction_current(efs_service *,uint64_t,es_transaction);
int es_publish(efs_service *,uint64_t,es_transaction,efs_prepublished,void *);
#endif
