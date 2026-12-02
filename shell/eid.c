#define _GNU_SOURCE
#include "eid_dispatch.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const uint64_t owner=1; /* The local controller assigns its sole session. */
static efs fs;
static efs_service svc;
const char *eid_error(int rc) {
    static const char *const names[]={"OK","IO","FORMAT","PATH","MISSING","EXISTS","KIND",
                                     "LIMIT","STATE","STOP","UNSUPPORTED","DENIED","STALE","PINNED"};
    return rc>=0 && rc<(int)(sizeof(names)/sizeof(*names))?names[rc]:"UNKNOWN";
}
static int read_block(void *c,uint64_t b,void *p) {
    return pread(*(int *)c,p,EFS_BLOCK,(off_t)b*EFS_BLOCK)==EFS_BLOCK;
}
static int write_block(void *c,uint64_t b,const void *p) {
    return pwrite(*(int *)c,p,EFS_BLOCK,(off_t)b*EFS_BLOCK)==EFS_BLOCK;
}
static int sync_disk(void *c) { return fsync(*(int *)c)==0; }
static int host_entropy(void *ctx,uint8_t out[16]) {
    (void)ctx;
    for(size_t n=0;n<16;) {
        ssize_t got=getrandom(out+n,16-n,0);
        if(got<0 && errno==EINTR) continue;
        if(got<=0) return 0;
        n+=(size_t)got;
    }
    return 1;
}
static int64_t now_ms(void) {
    struct timespec t;
    return clock_gettime(CLOCK_MONOTONIC,&t)?0:(int64_t)t.tv_sec*1000+t.tv_nsec/1000000;
}
static int serve(int socket,int interactive,es_transaction *tx,int *sealed,const char *scope) {
    int64_t deadline=now_ms()+15000;
    for(unsigned i=0;i<EI_MAX_REQUESTS;i++) {
        int64_t left=deadline-now_ms();
        if(!interactive && left<=0) { fputs("eid: worker timed out\n",stderr); return 0; }
        struct pollfd p={.fd=socket,.events=POLLIN};
        int n=poll(&p,1,interactive?-1:left>0?(int)left:0);
        if(n<0 && errno==EINTR) { --i; continue; }
        if(!n) { fputs("eid: worker timed out\n",stderr); return 0; }
        if(n<0) return 0;
        ei_request q;
        ssize_t got=recv(socket,&q,sizeof(q),MSG_TRUNC);
        if(!got) return 1;
        if(got!=(ssize_t)sizeof(q)) return 0;
        ei_reply a={0};
        eid_dispatch(&fs,&svc,owner,scope,tx,sealed,&q,&a);
        if(send(socket,&a,sizeof(a),MSG_NOSIGNAL)!=(ssize_t)sizeof(a)) return 0;
    }
    fputs("eid: storage request budget exceeded\n",stderr);
    return 0;
}
static int worker_limits(pid_t parent) {
    const struct rlimit cpu={10,12},as={256u<<20,256u<<20},core={0,0};
    return !prctl(PR_SET_PDEATHSIG,SIGKILL) && getppid()==parent &&
           !prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0) && !setrlimit(RLIMIT_CPU,&cpu) &&
           !setrlimit(RLIMIT_AS,&as) && !setrlimit(RLIMIT_CORE,&core);
}
static int usage(void) {
    fputs("usage: eid --image FILE [--scope /work] [--commit] [-e SOURCE | run FILE | runfs PATH | repl]\n",stderr);
    return 2;
}
int main(int argc,char **argv) {
    const char *path=0,*scope="/work",*mode="repl",*src=0;
    int approval=0;
    for(int i=1;i<argc;i++) {
        if(!strcmp(argv[i],"--image") && i+1<argc && !path) path=argv[++i];
        else if(!strcmp(argv[i],"--scope") && i+1<argc) scope=argv[++i];
        else if(!strcmp(argv[i],"--commit") && !approval) approval=1;
        else if((!strcmp(argv[i],"-e") || !strcmp(argv[i],"run") || !strcmp(argv[i],"runfs")) && i+2==argc) {
            mode=argv[i]; src=argv[++i]; break;
        } else if(!strcmp(argv[i],"repl") && i+1==argc) break;
        else return usage();
    }
    if(!path) return usage();
    int pair[2],status=0,rc=1;
    if(socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,pair)) { perror("eid: socket"); return 1; }
    pid_t parent=getpid(),pid=fork();
    if(pid<0) { perror("eid: fork"); return 1; }
    if(!pid) {
        close(pair[0]);
        /* No image has been opened yet. Keep only stdio and this endpoint. */
        unsigned socket=(unsigned)pair[1];
        if(socket<3 || (socket>3 && close_range(3,socket-1,0)) ||
           close_range(socket+1,~0u,0) || !worker_limits(parent)) _exit(125);
        int result=eid_luau(pair[1],mode,src);
        if(fflush(stdout)) result=1;
        _exit(result);
    }
    close(pair[1]);
    int disk=open(path,(approval?O_RDWR:O_RDONLY)|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    int running=0,sealed=0;
    es_transaction tx={0};
    if(disk<0) perror("eid: image");
    else {
        struct stat st;
        if(fstat(disk,&st) || !S_ISREG(st.st_mode) || st.st_size<=0 ||
           st.st_size%EFS_BLOCK || flock(disk,(approval?LOCK_EX:LOCK_SH)|LOCK_NB))
            fputs("eid: expected an unlocked, block-aligned regular image\n",stderr);
        else {
            /* A preview gets an in-memory draft but the fd is read-only. No
               direct staging right is granted, and only this parent publishes. */
            efs_device dev={&disk,(uint64_t)(st.st_size/EFS_BLOCK),read_block,write_block,sync_disk};
            int err=efs_mount(&fs,dev);
            if(!err) {
                efs_set_entropy(&fs,host_entropy,0);
                es_bind(&svc,&fs); err=es_grant(&svc,owner,scope,0);
            }
            if(err) fprintf(stderr,"eid: mounting image or granting scope: %s\n",eid_error(err));
            else running=serve(pair[0],!src,&tx,&sealed,scope);
        }
    }
    if(!running) (void)kill(pid,SIGKILL);
    close(pair[0]);
    pid_t w;
    do { w=waitpid(pid,&status,0); } while(w<0 && errno==EINTR);
    if(running && w==pid && WIFEXITED(status) && WEXITSTATUS(status)==0) {
        rc=0;
        if(tx.value && approval) {
            int err=sealed?es_publish(&svc,owner,tx,0,0):ES_DENIED;
            if(err) { fprintf(stderr,"eid: not published: %s (seal the draft first)\n",eid_error(err)); rc=1; }
            else fprintf(stderr,"eid: published generation %llu\n",(unsigned long long)efs_generation(&fs));
        }
    } else if(running && w==pid && WIFSIGNALED(status))
        fprintf(stderr,"eid: worker stopped (signal %d); not published\n",WTERMSIG(status));
    else if(running && w==pid && WIFEXITED(status) && WEXITSTATUS(status)==125)
        fputs("eid: worker isolation setup failed\n",stderr);
    es_disconnect(&svc,owner);
    if(disk>=0) close(disk);
    return rc;
}
