/* Mount a raw EidolonFS image read-only and print every file's size, CRC-32C
 * and path, one per line, reading each file through the filesystem. */
#define _POSIX_C_SOURCE 200809L
#include "efs.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static efs f;
static int fd;
static uint8_t data[64<<20];

static int rd(void *c,uint64_t n,void *p) {
    (void)c;
    return pread(fd,p,EFS_BLOCK,(off_t)(n*EFS_BLOCK))==EFS_BLOCK;
}
int main(int argc,char **argv) {
    struct stat st;
    if(argc!=2 || (fd=open(argv[1],O_RDONLY))<0 || fstat(fd,&st) || st.st_size%EFS_BLOCK) {
        fprintf(stderr,"usage: efs-read-all IMAGE\n");
        return 2;
    }
    efs_device dev={0,(uint64_t)st.st_size/EFS_BLOCK,rd,0,0};
    efs_rc rc=efs_mount(&f,dev);
    if(rc) { fprintf(stderr,"mount refused rc=%d\n",(int)rc); return 1; }
    efs_entry_info e;
    unsigned files=0;
    for(unsigned i=0;efs_entry(&f,0,i,&e);i++) {
        if(e.kind!=EFS_FILE) continue;
        if(e.size>sizeof(data)) { fprintf(stderr,"%s: too large for this reader\n",e.path); return 1; }
        size_t got=0;
        rc=efs_read(&f,0,e.path,0,data,(size_t)e.size,&got);
        if(rc || got!=e.size) { fprintf(stderr,"%s: read rc=%d got=%zu\n",e.path,(int)rc,got); return 1; }
        printf("%llu %08x %s\n",(unsigned long long)e.size,(unsigned)efs_crc(data,got),e.path);
        ++files;
    }
    fprintf(stderr,"efs-read-all: %u files from generation %llu\n",files,(unsigned long long)efs_generation(&f));
    return 0;
}
