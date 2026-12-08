#ifndef EIDOLON_MODEL_WIRE_H
#define EIDOLON_MODEL_WIRE_H

#include <stddef.h>
#include <stdint.h>
#include "tool_link.h"

enum {
    MW_VERSION=2, MW_REQUEST=1, MW_SUCCESS=2, MW_REFUSED=3,
    MW_INBOX_LIST=4, MW_INBOX_READ=5, MW_INBOX_APPEND=6, MW_INBOX_MAX=2089,
    MW_TOOL_REQUEST=7, MW_TOOL_RESULT=8, MW_TOOL_CANCEL=9,
    MW_DELIMITER=0x7e, MW_ESCAPE=0x7d, MW_ESC_XOR=0x20,
    MW_HEADER=14, MW_CHECK=4, MW_MAX_REQUEST=4096, MW_MAX_REPLY=65536,
    MW_MAX_MESSAGES=8, MW_MESSAGE_HEADER=3
};

typedef struct {
    uint8_t *storage;
    size_t capacity, used;
    uint32_t check;
    unsigned opened, escaped, invalid;
} mw_reader;

typedef struct {
    uint8_t kind;
    uint64_t request;
    const uint8_t *payload;
    uint32_t length;
} mw_frame;

static inline uint64_t mw_get(const uint8_t *p,unsigned n) {
    uint64_t out=0;
    for(unsigned i=0;i<n;i++) out|=(uint64_t)p[i]<<(8*i);
    return out;
}

static inline void mw_put(uint8_t *p,unsigned n,uint64_t value) {
    for(unsigned i=0;i<n;i++) p[i]=(uint8_t)(value>>(8*i));
}

static inline uint32_t mw_crc_byte(uint32_t crc,uint8_t value) {
    crc^=value;
    for(unsigned i=0;i<8;i++) crc=(crc>>1)^(UINT32_C(0xedb88320)&(0u-(crc&1u)));
    return crc;
}

static inline unsigned mw_limit(unsigned kind) {
    if(kind==MW_REQUEST) return MW_MAX_REQUEST;
    if(kind==MW_SUCCESS) return MW_MAX_REPLY;
    if(kind>=MW_INBOX_LIST && kind<=MW_INBOX_APPEND) return MW_INBOX_MAX;
    if(kind==MW_TOOL_REQUEST) return GU_TOOL_REQUEST_MAX;
    if(kind==MW_TOOL_RESULT) return GU_TOOL_LOG_MAX+1;
    return 0;
}

static inline int mw_header(uint8_t *p,unsigned kind,uint64_t request,uint32_t length) {
    if(kind<MW_REQUEST || kind>MW_TOOL_CANCEL || !request || length>mw_limit(kind)) return 0;
    p[0]=MW_VERSION;
    p[1]=(uint8_t)kind;
    mw_put(p+2,8,request);
    mw_put(p+10,4,length);
    return 1;
}

static inline void mw_reader_init(mw_reader *r,uint8_t *storage,size_t capacity) {
    *r=(mw_reader){.storage=storage,.capacity=capacity,.check=UINT32_MAX};
}

static inline int mw_read(mw_reader *r,uint8_t byte,mw_frame *frame) {
    if(byte==MW_DELIMITER) {
        int ok=0;
        if(!r->invalid && !r->escaped && r->used>=MW_HEADER+MW_CHECK &&
           r->check==UINT32_C(0xdebb20e3)) {
            const uint8_t *p=r->storage;
            const uint8_t kind=p[1];
            const uint64_t request=mw_get(p+2,8);
            const uint32_t length=(uint32_t)mw_get(p+10,4);
            if(p[0]==MW_VERSION && request && kind>=MW_REQUEST && kind<=MW_TOOL_CANCEL &&
               length<=mw_limit(kind) && length==r->used-MW_HEADER-MW_CHECK) {
                *frame=(mw_frame){kind,request,p+MW_HEADER,length};
                ok=1;
            }
        }
        r->opened=1;
        r->escaped=r->invalid=0;
        r->used=0;
        r->check=UINT32_MAX;
        return ok;
    }
    if(!r->opened || r->invalid) return 0;
    if(r->escaped) {
        r->escaped=0;
        byte^=MW_ESC_XOR;
        if(byte!=MW_DELIMITER && byte!=MW_ESCAPE) { r->invalid=1; return 0; }
    } else if(byte==MW_ESCAPE) {
        r->escaped=1;
        return 0;
    }
    if(r->used==r->capacity) { r->invalid=1; return 0; }
    r->storage[r->used++]=byte;
    r->check=mw_crc_byte(r->check,byte);
    return 0;
}

#endif
