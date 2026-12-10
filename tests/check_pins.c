#include "efs_service_internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
enum { BLOCKS=192, PIN_START=BLOCKS-1-EFS_PIN_SPAN };
static uint8_t saved[BLOCKS][EFS_BLOCK], volatile_disk[BLOCKS][EFS_BLOCK],
               durable[BLOCKS][EFS_BLOCK], data[6*EFS_BLOCK], out[6*EFS_BLOCK];
static efs fs;
static unsigned writes, fail_at, mode, unreadable;
static void put(uint8_t *b,unsigned n,uint64_t x) {
    for(unsigned i=0;i<n;i++) b[i]=(uint8_t)(x>>(8*i));
}
static void seal(uint8_t *b) { put(b+4092,4,efs_crc(b,4092)); }
static int rd(void *ctx,uint64_t n,void *p) {
    (void)ctx; assert(n<BLOCKS);
    if(unreadable && n==unreadable) return 0;
    memcpy(p,volatile_disk[n],EFS_BLOCK); return 1;
}
static int wr(void *ctx,uint64_t n,const void *p) {
    (void)ctx; assert(n<BLOCKS);
    if(++writes==fail_at) {
        if(mode) memcpy(durable[n],p,512);
        return 0;
    }
    memcpy(volatile_disk[n],p,EFS_BLOCK);
    if(mode==2) memcpy(durable[n],p,EFS_BLOCK);
    return 1;
}
static int flush(void *ctx) {
    (void)ctx;
    if(++writes==fail_at && mode!=2) return 0;
    memcpy(durable,volatile_disk,sizeof(durable));
    return writes!=fail_at;
}
static const efs_device dev={0,BLOCKS,rd,wr,flush};
static void restart(void) {
    memcpy(volatile_disk,durable,sizeof(durable));
    writes=fail_at=mode=unreadable=0;
    assert(efs_mount(&fs,dev)==EFS_OK);
    writes=0; /* isolate operation fault counters from recovery fences */
}
static void format(unsigned features) {
    memset(durable,0,sizeof(durable));
    uint8_t *b=durable[0];
    memcpy(b,"EIDFS003",8); put(b+8,4,3); put(b+12,4,4096);
    put(b+16,8,BLOCKS); put(b+24,8,1); put(b+32,8,1); put(b+56,8,features);
    b[64]=0xc9; seal(b);
    b=durable[1]; memcpy(b,"EFSROOT3",8); put(b+8,8,1); put(b+32,8,2); seal(b);
    restart();
}
static void publish(uint8_t mark,unsigned streaming) {
    memset(data,mark,sizeof(data));
    assert(!efs_begin(&fs,"/"));
    if(streaming) {
        assert(!efs_stream_begin(&fs,"/file",sizeof(data)));
        assert(!efs_stream_push(&fs,data,sizeof(data)) && !efs_stream_finish(&fs));
    } else assert(!efs_replace(&fs,"/file",data,sizeof(data)));
    assert(!efs_commit(&fs,0,0));
}
static void prove(const efs_pin *pin,uint8_t mark) {
    size_t n=0;
    assert(!efs_read_pin(&fs,pin,"/file",0,out,sizeof(out),&n) && n==sizeof(out));
    for(unsigned j=0;j<n;j++) assert(out[j]==mark);
}
static void reader_survives(const efs_pin *pin) {
    static efs_service service;
    es_bind(&service,&fs);
    es_version version;
    es_transaction tx;
    es_object before,edit;
    assert(efs_has_pin(&fs,pin->gen));
    assert(!es_grant(&service,99,"/",0) && !es_version_open(&service,99,pin->gen,&version));
    assert(!es_open(&service,99,(es_transaction){0},version,"/file",&before));
    assert(!es_begin(&service,99,&tx) && !es_open(&service,99,tx,(es_version){0},"/file",&edit));
    assert(!es_replace(&service,99,edit,"new",3) && !es_seal(&service,99,tx));
    assert(!es_publish(&service,99,tx,0,0));
    size_t n=0;
    assert(!es_read(&service,99,before,0,out,sizeof(out),&n) && n==sizeof(out) && out[0]==0x31);
    es_disconnect(&service,99);
}
static void recycled(void) {
    static uint8_t before[BLOCKS][EFS_BLOCK], tombstoned[BLOCKS][EFS_BLOCK];
    efs_pin keep, retired, replacement, not_returned, wrong;
    size_t got;
    unsigned cuts=0;
    format(EFS_FEATURE_PINS|EFS_FEATURE_RECYCLE);
    assert(!efs_begin(&fs,"/") && !efs_create(&fs,"/file",EFS_FILE) && !efs_commit(&fs,0,0));
    publish(0x11,0); assert(!efs_pin_current(&fs,&keep,0,0));
    publish(0x22,0); assert(!efs_pin_current(&fs,&retired,0,0));
    restart(); assert(efs_retire_pin(&fs,&retired,0,0)==EFS_DENIED && !writes);
    publish(0x33,0); publish(0x44,0); restart();
    assert(efs_retire_pin(&fs,&retired,&retired,1)==EFS_DENIED && !writes);
    wrong=retired; wrong.digest[0]^=1;
    assert(efs_retire_pin(&fs,&wrong,0,0)==EFS_STALE && !writes);
    memcpy(before,durable,sizeof(before));
    for(unsigned scheme=0;scheme<3;scheme++) for(unsigned step=1;step<=4;step++) {
        memcpy(durable,before,sizeof(before)); restart();
        mode=scheme; fail_at=step;
        assert(efs_retire_pin(&fs,&retired,&keep,1)==EFS_IO && !efs_generation(&fs));
        restart(); prove(&keep,0x11);
        assert(!fs.pin_damaged && fs.dev.write);
        if(efs_has_pin(&fs,retired.gen)) prove(&retired,0x22);
        assert(!efs_retire_pin(&fs,&retired,&keep,1));
        assert(!efs_pin_current(&fs,&replacement,0,0));
        restart(); prove(&replacement,0x44); prove(&keep,0x11);
        assert(efs_read_pin(&fs,&retired,"/file",0,out,1,&got)==EFS_STALE);
        ++cuts;
    }
    memcpy(durable,before,sizeof(before)); restart();
    assert(!efs_retire_pin(&fs,&retired,&keep,1));
    restart(); assert(!efs_retire_pin(&fs,&retired,&keep,1) && !writes);
    /* One tombstone plus the original live mirror is a legal cut state. */
    unsigned at=PIN_START+EFS_PIN_STRIDE;
    memcpy(durable[at],before[at],EFS_BLOCK);
    memcpy(tombstoned,durable,sizeof(tombstoned));
    restart();
    assert(!efs_pin_current(&fs,&replacement,0,0));
    unsigned steps=writes;
    assert(steps==8); /* tombstone repair, then the six steps of a pin */
    for(unsigned scheme=0;scheme<3;scheme++) for(unsigned step=1;step<=steps;step++) {
        memcpy(durable,tombstoned,sizeof(tombstoned)); restart();
        mode=scheme; fail_at=step;
        assert(efs_pin_current(&fs,&not_returned,0,0)==EFS_IO && !efs_generation(&fs));
        restart(); prove(&keep,0x11);
        assert(!fs.pin_damaged && fs.dev.write);
        assert(efs_read_pin(&fs,&retired,"/file",0,out,1,&got)==EFS_STALE);
        if(efs_has_pin(&fs,replacement.gen)) prove(&replacement,0x44);
        assert(!efs_pin_current(&fs,&not_returned,0,0));
        restart(); prove(&replacement,0x44); prove(&keep,0x11);
        ++cuts;
    }
    memcpy(durable,tombstoned,sizeof(tombstoned)); restart();
    unreadable=at;
    assert(!efs_mount(&fs,dev) && fs.pin_damaged && !fs.dev.write);
    prove(&keep,0x11);
    memcpy(durable,before,sizeof(before)); restart();
    /* A failed first flush can leave a valid tombstone visible only in
       device cache. Remount must fence it before offering space to writers. */
    fail_at=2;
    assert(efs_retire_pin(&fs,&retired,&keep,1)==EFS_IO);
    assert(memcmp(volatile_disk[at+1],durable[at+1],EFS_BLOCK));
    fail_at=writes+1;
    assert(efs_mount(&fs,dev)==EFS_IO && !efs_generation(&fs));
    fail_at=0;
    assert(!efs_mount(&fs,dev) && !fs.pin_damaged && !efs_has_pin(&fs,retired.gen));
    assert(!memcmp(volatile_disk[at+1],durable[at+1],EFS_BLOCK));
    memcpy(durable,before,sizeof(before)); restart();
    durable[at][48]^=1; restart();
    uint64_t reclaimed=efs_retained_root(&fs,fs.archived[1].gen)->runs[0].physical;
    assert(reclaimed && !efs_retire_pin(&fs,&retired,&keep,1)); /* preserve sole good mirror */
    restart(); assert(!efs_has_pin(&fs,retired.gen));
    assert(!efs_begin(&fs,"/") && !efs_stream_begin(&fs,"/file",sizeof(data)));
    assert(fs.stream.base==reclaimed); /* now free in both live roots and all archives */
    memset(data,0x55,sizeof(data));
    assert(!efs_stream_push(&fs,data,sizeof(data)) && !efs_stream_finish(&fs) && !efs_commit(&fs,0,0));
    restart(); prove(&keep,0x11);
    assert(volatile_disk[reclaimed][0]==0x55);
    printf("EFS recycle: %u retirement/publication cuts, protected roots, physical reuse, remount/retry, I/O quarantine PASS\n",cuts);
}
int main(void) {
    efs_pin choices[EFS_PIN_COUNT],wrong;
    format(EFS_FEATURE_PINS); assert(!efs_begin(&fs,"/") && !efs_create(&fs,"/file",EFS_FILE) &&
                     !efs_commit(&fs,0,0));
    publish(0x31,0); restart();
    assert(!efs_pin_current(&fs,&choices[0],0,0));
    restart(); prove(&choices[0],0x31);
    publish(0x45,0); restart();
    memcpy(saved,durable,sizeof(saved));
    assert(!efs_pin_current(&fs,&choices[1],0,0));
    unsigned steps=writes;
    assert(steps==6); /* root header copy, fence, two descriptor mirrors each written and fenced */
    for(unsigned scheme=0;scheme<3;scheme++) for(unsigned at=1;at<=steps;at++) {
        memcpy(durable,saved,sizeof(saved)); restart();
        mode=scheme; fail_at=at;
        assert(efs_pin_current(&fs,&wrong,0,0)==EFS_IO && !efs_generation(&fs));
        restart(); prove(&choices[0],0x31);
        size_t got=0;
        if(efs_read_pin(&fs,&choices[1],"/file",0,out,1,&got)!=EFS_STALE) prove(&choices[1],0x45);
        if(fs.pin_damaged) assert(!fs.dev.write);
    }
    memcpy(durable,saved,sizeof(saved)); restart();
    reader_survives(&choices[0]);
    memcpy(durable,saved,sizeof(saved)); restart();
    assert(!efs_pin_current(&fs,&choices[1],0,0));
    for(unsigned i=2;i<EFS_PIN_COUNT;i++) {
        publish((uint8_t)(0x50+i),i%2); restart();
        assert(!efs_pin_current(&fs,&choices[i],0,0));
    }
    for(unsigned j=0;j<70;j++) { publish((uint8_t)j,j%2); restart(); }
    prove(&choices[0],0x31); prove(&choices[1],0x45);
    for(unsigned i=2;i<EFS_PIN_COUNT;i++) prove(&choices[i],(uint8_t)(0x50+i));
    assert(!efs_pin_available(&fs));
    assert(efs_pin_current(&fs,&wrong,0,0)==EFS_LIMIT && fs.diag.reason==EFS_DIAG_PINS && !writes);
    wrong=choices[0]; wrong.digest[11]^=1;
    size_t n;
    assert(efs_read_pin(&fs,&wrong,"/file",0,out,1,&n)==EFS_STALE);
    durable[PIN_START][48]^=1;
    restart(); prove(&choices[0],0x31);
    assert(fs.dev.write); /* intact mirror is sufficient */
    durable[PIN_START+1][48]^=1;
    restart(); prove(&choices[1],0x45);
    assert(fs.pin_damaged && !fs.dev.write &&
           efs_read_pin(&fs,&choices[0],"/file",0,out,1,&n)==EFS_STALE);
    printf("EFS pins: 4 versions retained across 70 later commits, %u pin crash cases, live service reader, mirror recovery/quarantine PASS\n",
           steps*3);
    recycled();
}
