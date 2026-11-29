#include "efs.h"
#include "serial.h"
#include "handoff.h"

static efs fs;
static uint8_t report[5*EFS_BLOCK];
static const uint8_t patch[]={0x45,0x49,0x44,0,0x34,0xff,0x13};
static const uint8_t task[]={0x4c,0x55,0x41,0x55,0x0a,0x00,0x50};
enum { POS=EFS_BLOCK-3, SPARSE=3*EFS_BLOCK+19 };

static _Noreturn void fail(const char *step,efs_rc rc) {
    serial_write("EIDOLON_FS_FAIL "); serial_write(step); serial_write(" rc=");
    serial_hex_width(rc,2); serial_write("\n"); eidolon_park();
}
static void ok(efs_rc rc,const char *step) { if(rc) fail(step,rc); }
static unsigned byte(unsigned i) { return (i*17u+(i>>8)+9u)&255u; }
static void verify(unsigned draft,unsigned changed) {
    size_t n=0;
    ok(efs_read(&fs,draft,"/work/weights.bin",0,report,sizeof(report),&n),"read weights");
    if(n!=3*EFS_BLOCK) fail("weight length",EFS_FORMAT);
    for(unsigned i=0;i<n;i++) {
        unsigned want=(changed && i>=POS && i<POS+sizeof(patch))?patch[i-POS]:byte(i);
        if(report[i]!=want) fail("weight byte",EFS_FORMAT);
    }
    efs_rc rc=efs_read(&fs,draft,"/work/agents/task.bin",0,report,sizeof(report),&n);
    if(!changed) {
        if(rc!=EFS_MISSING) fail("unexpected task",rc);
    } else {
        ok(rc,"read task");
        if(n!=SPARSE+sizeof(task)) fail("sparse length",EFS_FORMAT);
        for(unsigned i=0;i<n;i++)
            if(report[i]!=(i<SPARSE?0:task[i-SPARSE])) fail("sparse contents",EFS_FORMAT);
    }
    if(!draft) {
        ok(efs_read(&fs,0,"/system/keep.bin",0,report,sizeof(report),&n),"read system");
        if(n!=1 || report[0]!=0x87) fail("system changed",EFS_FORMAT);
    }
}
#if EIDOLON_FS_OP==2
static int cut(void *arg) {
    (void)arg;
    serial_write("EIDOLON_FS_CUT stage=pre-publication\n");
    eidolon_park(); /* QEMU integration runner now kills the guest. */
}
#endif
void efs_fixture(efs_device dev,const uint8_t id[16]) {
    ok(efs_mount_expected(&fs,dev,id),"mount");
    uint64_t gen=efs_generation(&fs);
    if(gen!=1 && gen!=2) fail("generation",EFS_FORMAT);
    verify(0,gen==2);
#if EIDOLON_FS_OP==0
    efs_oid oid;
    efs_rc id_rc=efs_identity(&fs,0,0,"/work/weights.bin",&oid);
    if(id_rc!=EFS_UNSUPPORTED) {
        ok(id_rc,"random identity");
        serial_write("EIDOLON_FS_RANDOM_ID ");
        for(unsigned i=0;i<sizeof(oid.bytes);i++) serial_hex_width(oid.bytes[i],2);
        serial_write("\n");
    }
#endif
#if EIDOLON_FS_OP!=0
    if(gen!=1) fail("expected initial image",EFS_STATE);
    ok(efs_begin(&fs,"/work"),"begin");
    size_t denied=0;
    if(efs_read(&fs,1,"/system/keep.bin",0,report,1,&denied)!=EFS_PATH_ERROR ||
       efs_create(&fs,"/work/../escape",EFS_FILE)!=EFS_PATH_ERROR)
        fail("scope escape",EFS_STATE);
    ok(efs_create(&fs,"/work/agents",EFS_DIR),"mkdir");
    ok(efs_create(&fs,"/work/agents/task.bin",EFS_FILE),"create");
    ok(efs_write(&fs,"/work/agents/task.bin",SPARSE,task,sizeof(task)),"write task");
    ok(efs_write(&fs,"/work/weights.bin",POS,patch,sizeof(patch)),"write weights");
    ok(efs_unlink(&fs,"/work/delete.me"),"unlink");
    verify(1,1);
    verify(0,0);
#if EIDOLON_FS_OP==1
    ok(efs_commit(&fs,0,0),"commit");
    verify(0,1);
#elif EIDOLON_FS_OP==2
    ok(efs_commit(&fs,cut,0),"cut did not halt");
#elif EIDOLON_FS_OP==3
    efs_discard(&fs);
    verify(0,0);
#endif
#endif
    efs_entry_info a;
    unsigned saw=0;
    for(unsigned i=0;efs_entry(&fs,0,i,&a);i++)
        if(a.path[0]=='/' && a.path[1]=='w' && a.path[6]=='d') saw++;
    if(saw!=(efs_generation(&fs)==1)) fail("unlink",EFS_FORMAT);
    serial_write("EIDOLON_FS_VERIFIED gen="); serial_hex_width(efs_generation(&fs),4);
    serial_write("\n");
}
