#ifndef EID_SHELL_IPC_H
#define EID_SHELL_IPC_H
#include <stdint.h>
/* Private local IPC for a forked worker, not a persistent wire ABI. */
enum { EI_BEGIN=1, EI_STAT, EI_READ, EI_WRITE, EI_MKDIR, EI_SEAL, EI_DISCARD, EI_GENERATION,
       EI_PUBLISHED_STAT, EI_PUBLISHED_READ, EI_WRITE_AT, EI_PACKAGE, EI_PACKAGE_RESOLVE, EI_PACKAGE_READ,
       EI_JOURNAL_AVAILABLE, EI_JOURNAL_OPEN, EI_JOURNAL_READ, EI_JOURNAL_APPEND, EI_JOURNAL_QUERY, EI_JOURNAL_CLOSE,
       EI_CAP_GRANTED, EI_CAP_READ, EI_CAP_STAT, EI_CAP_CLOSE,
       EI_CAP_WRITE, EI_CAP_WRITE_AT, EI_CAP_SEAL, EI_JOURNAL_FRESH, EI_JOURNAL_RESUME, EI_JOURNAL_SCOPE,
       EI_DIR_READ, EI_DIR_CREATE, EI_DIR_REPLACE, EI_DIR_RENAME, EI_DIR_SEAL };
enum { EI_JOURNAL_DATA=160 };
enum { EJ_OK, EJ_ABSENT, EJ_STALE, EJ_CONFLICT, EJ_RETRY, EJ_REFUSED, EJ_STORAGE, EJ_LIMIT, EJ_RESYNC };
enum { EI_PATH=128, EI_DATA=4096, EI_SOURCE=65536, EI_MAX_REQUESTS=4096 };
typedef struct {
    unsigned op,n;
    uint64_t offset;
    char path[EI_PATH];
    unsigned char bytes[EI_DATA];
    uint64_t capability;
} ei_request;
typedef struct {
    int rc;
    unsigned kind,n;
    uint64_t value;
    unsigned char bytes[EI_DATA];
} ei_reply;
#ifdef __cplusplus
extern "C" {
#endif
int eid_luau(int peer,const char *mode,const char *value);
const char *eid_error(int);
#ifdef __cplusplus
}
#endif
#endif
