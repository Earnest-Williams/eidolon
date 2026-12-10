#define _POSIX_C_SOURCE 200809L
#include "efs_service_internal.h"
#include "efs_worker_demo.h"
#include <assert.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { BLOCKS=256 };
static efs fs;
static efs_service svc;
static int volume;
static unsigned write_count;
static int rd(void *c,uint64_t at,void *p) {
    return pread(*(int *)c,p,EFS_BLOCK,(off_t)(at*EFS_BLOCK))==EFS_BLOCK;
}
static int wr(void *c,uint64_t at,const void *p) {
    ++write_count;
    return pwrite(*(int *)c,p,EFS_BLOCK,(off_t)(at*EFS_BLOCK))==EFS_BLOCK;
}
static int flush(void *c) { return fsync(*(int *)c)==0; }
static efs_device dev={&volume,BLOCKS,rd,wr,flush};
static void le(uint8_t *b,unsigned n,uint64_t x) {
    for(unsigned i=0;i<n;i++) b[i]=(uint8_t)(x>>(8*i));
}
static void seal(uint8_t *b) { le(b+4092,4,efs_crc(b,4092)); }
static void format(void) {
    uint8_t b[EFS_BLOCK]={0};
    assert(!ftruncate(volume,BLOCKS*EFS_BLOCK));
    memcpy(b,"EIDFS003",8); le(b+8,4,3); le(b+12,4,EFS_BLOCK);
    le(b+16,8,BLOCKS); le(b+24,8,1); le(b+32,8,1); b[64]=0x35; seal(b);
    assert(wr(&volume,0,b)); memset(b,0,sizeof(b));
    memcpy(b,"EFSROOT3",8); le(b+8,8,1); le(b+32,8,2); seal(b);
    assert(wr(&volume,1,b) && flush(&volume));
    assert(!efs_mount(&fs,dev));
    assert(!efs_begin(&fs,"/"));
    assert(!efs_create(&fs,"/system",EFS_DIR));
    assert(!efs_create(&fs,"/system/keep.bin",EFS_FILE));
    assert(!efs_replace(&fs,"/system/keep.bin","Y",1));
    assert(!efs_create(&fs,"/work",EFS_DIR));
    assert(!efs_commit(&fs,0,0));
}
static void remount(const char *path) {
    assert(!close(volume));
    volume=open(path,O_RDWR); assert(volume>=0 && !efs_mount(&fs,dev));
    es_bind(&svc,&fs);
    write_count=0;
}
static ew_reply exchange(void *ctx,const ew_request *q) {
    int peer=*(int *)ctx;
    ew_reply a={.rc=ES_IO};
    if(send(peer,q,sizeof(*q),0)!=(ssize_t)sizeof(*q) ||
       recv(peer,&a,sizeof(a),0)!=(ssize_t)sizeof(a)) _exit(100);
    return a;
}
static void process(unsigned interrupt) {
    int pair[2];
    assert(!socketpair(AF_UNIX,SOCK_SEQPACKET,0,pair));
    pid_t pid=fork(); assert(pid>=0);
    if(!pid) {
        close(pair[0]); close(volume);
        ew_request req={0}; uint64_t ignored=0;
        uint8_t code=(uint8_t)ew_demo(&req,exchange,&pair[1],interrupt,&ignored);
        if(send(pair[1],&code,1,0)!=1) _exit(99);
        uint8_t ack=0;
        if(recv(pair[1],&ack,1,0)!=1) _exit(98);
        _exit(code);
    }
    close(pair[1]);
    es_transaction tx={0};
    ew_request q;
    int status;
    assert(!es_grant(&svc,1,"/work",ES_STAGE_DISK));
    for(;;) {
        ssize_t n=recv(pair[0],&q,sizeof(q),0);
        if(n==1) { assert(*(uint8_t *)&q==0); break; }
        assert(n==(ssize_t)sizeof(q));
        ew_reply a=ew_dispatch(&svc,1,&q);
        if(q.op==EW_BEGIN) tx.value=a.token;
        assert(send(pair[0],&a,sizeof(a),0)==(ssize_t)sizeof(a));
    }
    efs_info info;
    assert(efs_stat(&fs,0,0,"/work/checkpoint",&info)==EFS_MISSING);
    if(interrupt) {
        assert(es_seal(&svc,1,tx)==ES_STATE);
        assert(write_count>0 && !kill(pid,SIGKILL));
        assert(waitpid(pid,&status,0)==pid && WIFSIGNALED(status) && WTERMSIG(status)==SIGKILL);
        es_disconnect(&svc,1);
        assert(es_publish(&svc,1,tx,0,0)==ES_STALE);
    } else {
        assert(!es_publish(&svc,1,tx,0,0));
        assert(es_seal(&svc,1,tx)==ES_STALE);
        uint8_t ack=1;
        assert(send(pair[0],&ack,1,0)==1);
        assert(waitpid(pid,&status,0)==pid && WIFEXITED(status) && !WEXITSTATUS(status));
        es_disconnect(&svc,1);
    }
    close(pair[0]);
}
static void handles(void) {
    es_version previous;
    es_transaction t;
    es_object o;
    assert(!es_grant(&svc,3,"/work",0) && !es_grant(&svc,4,"/work",0));
    assert(!es_version_open(&svc,3,2,&previous));
    assert(es_version_close(&svc,4,previous)==ES_STALE);
    assert(!es_begin(&svc,4,&t));
    assert(!es_open(&svc,4,t,(es_version){0},"/work/checkpoint",&o));
    assert(es_stream_open(&svc,4,o,100)==ES_DENIED);
    assert(es_publish(&svc,4,t,0,0)==ES_DENIED);
    es_info info;
    assert(es_stat(&svc,3,o,&info)==ES_STALE);
    assert(!es_replace(&svc,4,o,"A",1) && !es_seal(&svc,4,t));
    assert(es_publish(&svc,4,t,0,0)==ES_PINNED);
    assert(!es_version_close(&svc,3,previous) && !es_publish(&svc,4,t,0,0));
    assert(es_stat(&svc,4,o,&info)==ES_STALE);
    assert(es_version_open(&svc,3,2,&previous)==ES_STALE);
}
int main(void) {
    char tmp[]="/tmp/eidolon-efs-worker.XXXXXX";
    volume=mkstemp(tmp); assert(volume>=0);
    format(); remount(tmp);
    process(1); remount(tmp);
    efs_info info;
    assert(efs_generation(&fs)==2 && efs_stat(&fs,0,0,"/work/checkpoint",&info)==EFS_MISSING);
    process(0); remount(tmp);
    assert(efs_generation(&fs)==3 && !efs_stat(&fs,0,0,"/work/checkpoint",&info) && info.size==EWD_SIZE);
    for(unsigned i=0;i<EWD_SIZE;) {
        uint8_t b[EFS_BLOCK]; size_t n=0;
        assert(!efs_read(&fs,0,"/work/checkpoint",i,b,sizeof(b),&n) && n>0);
        for(unsigned j=0;j<n;j++) assert(b[j]==ew_byte(i+j));
        i+=(unsigned)n;
    }
    handles();
    assert(!close(volume) && !unlink(tmp));
    puts("EFS worker: separate process, scoped IPC, denied publication, killed staging, cold reopen, pinned versions PASS");
}
