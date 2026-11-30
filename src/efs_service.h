#ifndef EFS_SERVICE_H
#define EFS_SERVICE_H
#include <stdint.h>
#include <stddef.h>
typedef struct efs_service efs_service;
typedef struct { uint64_t value; } es_transaction;
typedef struct { uint64_t value; } es_version;
typedef struct { uint64_t value; } es_object;
/* created/modified: UTC nanoseconds, 0 unknown; timed: the volume keeps times. */
typedef struct { uint64_t size; unsigned kind; uint64_t created, modified; unsigned timed; } es_info;
/* Owner IDs are supplied by the trusted transport, never the request. These
 * are session-local references, not bearer credentials. Zero is invalid. */
enum { ES_FILE=1, ES_DIR=2 };
enum { ES_OK, ES_IO, ES_FORMAT, ES_PATH, ES_MISSING, ES_EXISTS, ES_KIND,
       ES_LIMIT, ES_STATE, ES_STOP, ES_UNSUPPORTED, ES_DENIED, ES_STALE, ES_PINNED };
enum { ES_STAGE_DISK=1 };
int es_begin(efs_service *,uint64_t,es_transaction *);
int es_version_open(efs_service *,uint64_t,uint64_t,es_version *);
int es_version_close(efs_service *,uint64_t,es_version);
int es_open(efs_service *,uint64_t,es_transaction,es_version,const char *,es_object *);
int es_close(efs_service *,uint64_t,es_object);
int es_create(efs_service *,uint64_t,es_transaction,const char *,unsigned);
int es_stat(efs_service *,uint64_t,es_object,es_info *);
int es_read(efs_service *,uint64_t,es_object,uint64_t,void *,size_t,size_t *);
int es_replace(efs_service *,uint64_t,es_object,const void *,size_t);
int es_resize(efs_service *,uint64_t,es_object,uint64_t);
int es_write(efs_service *,uint64_t,es_object,uint64_t,const void *,size_t);
int es_stream_open(efs_service *,uint64_t,es_object,uint64_t);
int es_stream_push(efs_service *,uint64_t,es_object,const void *,size_t);
int es_stream_close(efs_service *,uint64_t,es_object);
/* Freezes the draft (including open object/stream capabilities). No disk
 * publication. Only trusted control-plane code can call es_publish. */
int es_seal(efs_service *,uint64_t,es_transaction);
int es_abort(efs_service *,uint64_t,es_transaction);
#endif
