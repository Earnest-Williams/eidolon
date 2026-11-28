#ifndef EIDOLON_OBJECT_STORE_H
#define EIDOLON_OBJECT_STORE_H
#include <stdint.h>
enum {
    ES_SECTOR=512, ES_MAX=4, ES_EXTENT=8, ES_BYTES=ES_SECTOR*ES_EXTENT,
    ES_OFFSET=128, ES_MANIFEST=16+ES_MAX*64,
    ES_SLOT=384, ES_IMPORT_META=448, ES_IMPORT=449, ES_ATTEMPT=481
};
struct es_disk {
    void *ctx;
    int (*read)(void *,uint64_t,uint8_t *);
    int (*write)(void *,uint64_t,const uint8_t *);
};
struct es_entry { char name[24]; uint32_t size; uint8_t hash[32]; };
struct es_manifest { unsigned count; struct es_entry entry[ES_MAX]; };
int es_decode(const uint8_t *,struct es_manifest *);
int es_verify(const struct es_disk *,unsigned first,const struct es_manifest *);
int es_copy(const struct es_disk *,const struct es_manifest *);
int es_open(const struct es_disk *,unsigned first,const struct es_manifest *,const char *,
            const uint8_t **,unsigned *);
#endif
