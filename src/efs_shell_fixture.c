#include "efs.h"
#include "serial.h"
#include "handoff.h"

/* Independent, read-only native witness for an image produced by the host
 * interpreter. The VM itself remains on the host in this milestone. */
static efs fs;
static void fails(const char *why) {
    serial_write("EIDOLON_SHELL_COLD_FAIL "); serial_write(why); serial_write("\n");
    eidolon_park();
}
static void exact(const char *path,const char *expected,size_t len) {
    uint8_t b[128];
    size_t got=0;
    if(efs_read(&fs,0,path,0,b,sizeof(b),&got) || got!=len) fails(path);
    for(size_t i=0;i<got;i++) if(b[i]!=(uint8_t)expected[i]) fails(path);
}
void efs_fixture(efs_device dev,const uint8_t id[16]) {
    dev.write=0; dev.flush=0;
    if(efs_mount_expected(&fs,dev,id) || efs_generation(&fs)!=3) fails("mount or generation");
    efs_info info;
    if(efs_stat(&fs,0,0,"/work/failed",&info)!=EFS_MISSING) fails("discarded draft survived");
    static const char script[]="local answer: number = 40\nanswer += 2\nfs.begin()\nfs.write(\"result\", tostring(answer))\nfs.seal()\nprint(answer)\n";
    exact("/work/answer.luau",script,sizeof(script)-1);
    exact("/work/result","42",2);
    exact("/system/keep","baseline",8);
    serial_write("EIDOLON_SHELL_COLD_OK gen=0003\n");
}
