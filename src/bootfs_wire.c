#include "bootfs.h"
static unsigned nz(const uint8_t *b,unsigned n) {
    unsigned a=0;
    while(n--) a|=*b++;
    return a;
}
static void copy(uint8_t *a,const uint8_t *b,unsigned n) {
    for(unsigned i=0;i<n;i++) a[i]=b[i];
}
static void put(uint8_t *a,uint64_t v,unsigned n) {
    for(unsigned i=0;i<n;i++) a[i]=(uint8_t)(v>>(i*8));
}
int bootfs_decode(const uint8_t *b,struct bootfs_binding *out) {
    if(!tw_read64(b) || !tw_bytes_equal(b+8,(const uint8_t *)"EIDPAIR1",8) ||
       !(out->pin.gen=tw_read64(b+32)) || !(out->bytes=tw_read32(b+104)) ||
       out->bytes>BOOTFS_CAPSULE || !nz(b+16,16) || !nz(b+40,32) ||
       !nz(b+72,32) || nz(b+108,TW_SECTOR-108)) return 0;
    copy(out->pin.uuid,b+16,16); copy(out->pin.digest,b+40,32); copy(out->hash,b+72,32);
    return 1;
}
void bootfs_encode(uint8_t *b,uint64_t os,const struct bootfs_binding *bind) {
    for(unsigned i=0;i<TW_SECTOR;i++) b[i]=0;
    put(b,os,8); copy(b+8,(const uint8_t *)"EIDPAIR1",8); copy(b+16,bind->pin.uuid,16);
    put(b+32,bind->pin.gen,8); copy(b+40,bind->pin.digest,32); copy(b+72,bind->hash,32);
    put(b+104,bind->bytes,4);
}
int bootfs_verify(efs *f,const struct bootfs_binding *bind,uint8_t *capsule) {
    size_t got=0;
    uint8_t hash[32],extra=0;
    if(efs_read_pin(f,&bind->pin,BOOTFS_PATH,0,capsule,bind->bytes,&got) || got!=bind->bytes ||
       efs_read_pin(f,&bind->pin,BOOTFS_PATH,bind->bytes,&extra,1,&got) || got) return 0;
    tw_hash(capsule,bind->bytes,hash);
    return tw_bytes_equal(hash,bind->hash,sizeof(hash));
}
