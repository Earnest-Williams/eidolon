#define HANDOFF_ACTIVE "/system/xor-component"
#define HANDOFF_ACTIVE_MANIFEST "/system/xor-build-manifest"

enum { HANDOFF_TIMEOUT_MS=4000, HANDOFF_READ_HANDLE=1,
       HANDOFF_WRITE_HANDLE=2, HANDOFF_STAGE_HANDLE=3,
       HANDOFF_RUN_SEALED=3 };

static struct {
    unsigned used, manifest_size;
    uint64_t input_generation;
    char trial_input[GU_ARG_BYTES_MAX+1];
    uint8_t input_hash[HANDOFF_INPUTS][HANDOFF_SHA_BYTES];
    uint8_t manifest[HANDOFF_MANIFEST_MAX];
    uint8_t artifact[GU_RT_STATIC_ELF_FILE_MAX];
} handoff_workspace;
static uint8_t handoff_vectors[J5_VECTOR_SIZE], handoff_expected[J5_RESULT_SIZE];
static uint8_t handoff_result[J5_RESULT_SIZE];
static unsigned handoff_result_n;

_Static_assert(J5_VECTOR_SIZE<=EI_DATA && J5_RESULT_SIZE<=EI_DATA &&
               HANDOFF_MANIFEST_MAX<=EI_DATA,"handoff messages fit the mailbox");
_Static_assert(HANDOFF_INPUTS<=GU_LAUNCH_FILES_MAX &&
               HANDOFF_INPUTS+1<=GU_LAUNCH_CAPS_MAX,"handoff inputs fit the launch");

static int handoff_equal(const uint8_t *a,const uint8_t *b,unsigned n) {
    for(unsigned i=0;i<n;i++) if(a[i]!=b[i]) return 0;
    return 1;
}
static void handoff_clear(void) {
    clear(&handoff_workspace,sizeof(handoff_workspace));
    clear(handoff_result,sizeof(handoff_result));
    handoff_result_n=0;
}
static void handoff_refuse(const char *reason) {
    serial_write("EIDOLON_HANDOFF_REFUSED reason=");
    serial_write(reason);
    serial_write("\n");
}
static void handoff_digest(const char *report,const uint8_t *digest) {
    serial_write(report);
    serial_write(" sha256=");
    for(unsigned i=0;i<HANDOFF_SHA_BYTES;i++) serial_hex_width(digest[i],2);
    serial_write("\n");
}
static uint64_t handoff_stage(uint64_t op,uint64_t handle,uint64_t arg,uint64_t reserved,const gu_mail *m) {
    const unsigned n=m->q.n;
    if(handle!=HANDOFF_STAGE_HANDLE || reserved || !n || n>EI_DATA ||
       handoff_workspace.manifest_size || arg!=handoff_workspace.used) return 0;
    if(op==GU_HANDOFF_APPEND) {
        if(n>sizeof(handoff_workspace.artifact)-handoff_workspace.used) return 0;
        bytes(handoff_workspace.artifact+handoff_workspace.used,m->q.bytes,n);
        handoff_workspace.used+=n;
        return 1;
    }
    if(!handoff_workspace.used || n<=HANDOFF_MANIFEST_HEAD || n>HANDOFF_MANIFEST_MAX) return 0;
    for(unsigned i=HANDOFF_MANIFEST_HEAD;i<n;i++) {
        const unsigned c=m->q.bytes[i];
        if(c!='\n' && c!='\t' && (c<32 || c>126)) return 0;
    }
    bytes(handoff_workspace.manifest,m->q.bytes,n);
    handoff_workspace.manifest_size=n;
    return 1;
}
static uint64_t handoff_trial_read(uint64_t handle,uint64_t offset,uint64_t n,gu_mail *m) {
    if(handle!=HANDOFF_READ_HANDLE || !n || n>EI_DATA) return 0;
    if(offset>=sizeof(handoff_vectors)) n=0;
    else {
        if(n>sizeof(handoff_vectors)-offset) n=sizeof(handoff_vectors)-offset;
        bytes(m->q.bytes,handoff_vectors+(size_t)offset,(size_t)n);
    }
    m->q.n=(unsigned)n;
    return 1;
}
static uint64_t handoff_trial_write(uint64_t handle,uint64_t offset,uint64_t mode,gu_mail *m) {
    if(handle!=HANDOFF_WRITE_HANDLE || offset || mode!=GU_WRITE_REPLACE ||
       handoff_result_n || m->q.n!=sizeof(handoff_result)) return 0;
    bytes(handoff_result,m->q.bytes,sizeof(handoff_result));
    handoff_result_n=sizeof(handoff_result);
    return 1;
}
static int handoff_oracle(void) {
    static const uint8_t expected_digest[32]={
        0xf8,0xab,0x45,0x8d,0x6d,0x66,0x2c,0x1a,
        0x29,0xa4,0x3c,0x51,0xd2,0xdb,0x74,0xe9,
        0x4b,0x04,0xcb,0xd2,0x8f,0xf6,0xc5,0x9e,
        0x77,0xc0,0xe1,0xed,0xa4,0xc2,0x57,0x8d
    };
    uint8_t digest[32];
    uint64_t state=UINT64_C(0x4c75624569646f6e);
    bytes(handoff_vectors,"EIDXOR01",J5_VECTOR_HEAD);
    for(unsigned i=J5_VECTOR_HEAD;i<sizeof(handoff_vectors);i++) {
        state^=state>>12;
        state^=state<<25;
        state^=state>>27;
        handoff_vectors[i]=(uint8_t)((state*UINT64_C(0x2545f4914f6cdd1d))>>56);
    }
    tw_hash(handoff_vectors,sizeof(handoff_vectors),digest);
    if(!handoff_equal(expected_digest,digest,sizeof(digest))) return 0;
    for(unsigned k=0;k<J5_VECTOR_CASES;k++) {
        const uint8_t *a=handoff_vectors+J5_VECTOR_HEAD+k*2*J5_OPERAND;
        uint8_t *out=handoff_expected+k*J5_RESULT_STRIDE;
        for(unsigned i=0;i<J5_RESULT_STRIDE;i++) out[i]=0xa5;
        for(unsigned i=0;i<J5_OPERAND;i++) {
            const unsigned v=a[i], w=a[J5_OPERAND+i];
            unsigned different=0;
            for(unsigned bit=1;bit<256;bit*=2)
                if((v&bit)!=(w&bit)) different+=bit;
            out[J5_CANARY+i]=(uint8_t)different;
        }
    }
    return 1;
}
static int handoff_read_span(void *ctx,uint64_t offset,void *out,size_t n) {
    if(offset>handoff_workspace.used || n>handoff_workspace.used-offset) return 0;
    bytes(out,(const uint8_t *)ctx+(size_t)offset,n);
    return 1;
}
static int handoff_admit(gu_elf_read read,void *ctx,size_t n,gu_static_elf_info *layout) {
    return gu_rt_inspect_static_read(read,ctx,n,layout)==GU_ELF_OK &&
           layout->mapped_pages<=FP_NATIVE_IMAGE_FRAMES;
}
/* A compiler's memory: its zero-filled statics (lub1 keeps its tables
   there; P2's lub1 has about 200 MiB of them) and configurable workspace
   more for its stack and maps, subject to the launch maximum. */
static uint64_t handoff_compiler_memory(const gu_static_elf_info *layout) {
    const uint64_t want=(uint64_t)layout->static_pages*PAGE+limits.value[LIM_WORKSPACE];
    return want;
}
static const char *handoff_execute(gu_elf_read read,void *ctx,size_t n,unsigned mode,
                                   const char *name,uint64_t files[HANDOFF_INPUTS],int compiler) {
    gu_sandbox *s=&worker_sandbox;
    launch_state *l=&s->launch;
    if(!boot_clock.calibrated || worker_draft_pending(s)) return "worker-unavailable";
    gu_static_elf_info layout;
    if(!handoff_admit(read,ctx,n,&layout)) return "unsupported-layout";
    if(limits_unreadable) return "limits-unreadable";
    const uint64_t duration=compiler?limits.value[LIM_COMPILER]:HANDOFF_TIMEOUT_MS;
    const uint64_t memory=compiler?handoff_compiler_memory(&layout):GU_LAUNCH_MEMORY_DEFAULT;
    if(duration>limits.value[LIM_MAX] || memory>limits.value[LIM_MEMORY_MAX]) return "over-budget";
    clear(l,sizeof(*l));
    const char *const argv[]={name};
    l->read=read;
    l->ctx=ctx;
    l->size=n;
    l->args=argv;
    l->argc=1;
    l->policy_revision=limits.revision;
    l->time_ms=duration;
    l->memory_bytes=memory;
    l->frame_parent=FRAME_SEED_NATIVE_PARENT;
    l->handoff_mode=mode;
    l->granted=GU_CAP_FILE_READ;
    if(mode==HANDOFF_BUILD) {
        l->granted|=GU_CAP_HANDOFF;
        /* A compiler's diagnostics go to the console (workbench builds):
           output never reaches the artifact, the manifest or the seal. */
        if(compiler) l->granted|=GU_CAP_CONSOLE;
        for(unsigned i=0;i<HANDOFF_INPUTS;i++) {
            l->files[i].handle=i+1;
            l->files[i].lease=files[i];
        }
        l->nfiles=HANDOFF_INPUTS;
        launch_caps(l);
        l->caps[l->ncaps++]=(gu_cap){GU_CAP_HANDOFF,HANDOFF_STAGE_HANDLE};
    } else if(mode==HANDOFF_RUN_SEALED) {
        l->files[0].handle=HANDOFF_READ_HANDLE;
        l->files[0].lease=files[0];
        l->nfiles=1;
        launch_caps(l);
    } else {
        l->granted|=GU_CAP_FILE_WRITE;
        l->caps[0]=(gu_cap){GU_CAP_FILE_READ,HANDOFF_READ_HANDLE};
        l->caps[1]=(gu_cap){GU_CAP_FILE_WRITE,HANDOFF_WRITE_HANDLE};
        l->ncaps=2;
    }
    l->active=1;
    l->root=s;
    l->cpu_left_ns=l->time_ms*UINT64_C(1000000);
    const uint64_t now=clk_monotonic_ns(&boot_clock);
    if(now>UINT64_MAX-l->cpu_left_ns) {
        clear(l,sizeof(*l));
        return "time-budget-unavailable";
    }
    l->deadline_ns=now+l->cpu_left_ns;
    l->status=255;
    worker(0);
    if(mode!=HANDOFF_TRIAL)
        for(unsigned i=0;i<(mode==HANDOFF_BUILD?HANDOFF_INPUTS:1);i++) files[i]=l->files[i].lease;
    const char *reason=l->reason?launch_end_name(l->reason):l->status?"nonzero-exit":0;
    launch_report(s,efs_generation(&fs));
    clear(l,sizeof(*l));
    return reason;
}
static int handoff_file(uint64_t lease,uint8_t *out,unsigned n) {
    for(unsigned off=0;off<n;) {
        const unsigned count=n-off>EI_DATA?EI_DATA:n-off;
        if(!elf_check_read(&lease,off,out+off,count)) return 0;
        off+=count;
    }
    return 1;
}
static int handoff_word(const char **arg,char path[GU_ARG_BYTES_MAX+1]) {
    const char *s=*arg;
    while(*s==' ') ++s;
    const char *start=s;
    while(*s && *s!=' ') ++s;
    const size_t n=(size_t)(s-start);
    if(n<7 || n>GU_ARG_BYTES_MAX || !prefix(start,"/work/")) return 0;
    bytes(path,start,n);
    path[n]=0;
    *arg=s;
    return 1;
}
static void handoff_build(const char *args,int compiler) {
    if(handoff_workspace.manifest_size) { handoff_refuse("sealed-workspace-pending"); return; }
    char paths[1+HANDOFF_INPUTS][GU_ARG_BYTES_MAX+1];
    for(unsigned i=0;i<1+HANDOFF_INPUTS;i++)
        if(!handoff_word(&args,paths[i])) { handoff_refuse("build-path"); return; }
    while(*args==' ') ++args;
    if(*args) { handoff_refuse("build-arguments"); return; }

    uint64_t leases[1+HANDOFF_INPUTS]={0};
    efs_info file;
    size_t build_n=0;
    const char *reason="build-input-unavailable";
    const uint64_t generation=efs_generation(&fs);
    for(unsigned i=0;i<1+HANDOFF_INPUTS;i++) {
        if(efs_lease_open(&fs,paths[i],&leases[i],&file)!=EFS_OK ||
           file.size>sizeof(handoff_workspace.artifact)) goto close;
        if(!i) build_n=(size_t)file.size;
        else {
            if(!handoff_file(leases[i],handoff_workspace.artifact,(unsigned)file.size)) goto close;
            tw_hash(handoff_workspace.artifact,(unsigned)file.size,handoff_workspace.input_hash[i-1]);
        }
    }
    clear(handoff_workspace.artifact,sizeof(handoff_workspace.artifact));
    if(efs_generation(&fs)!=generation) goto close;
    handoff_workspace.input_generation=generation;
    bytes(handoff_workspace.trial_input,paths[2],dir_name_length(paths[2])+1);
    reason=handoff_execute(elf_check_read,&leases[0],build_n,HANDOFF_BUILD,paths[0],leases+1,compiler);
close:
    for(unsigned i=0;i<1+HANDOFF_INPUTS;i++)
        if(leases[i] && efs_lease_close(&fs,leases[i])!=EFS_OK) reason="storage-error";
    if(!reason && !handoff_workspace.manifest_size) reason="unsealed";
    if(reason) {
        handoff_clear();
        handoff_refuse(reason);
    } else handoff_digest("EIDOLON_HANDOFF_SEALED",handoff_workspace.manifest);
}
static const char *handoff_test(void) {
    if(!handoff_oracle()) return "oracle-digest";
    handoff_result_n=0;
    const char *reason=handoff_execute(handoff_read_span,handoff_workspace.artifact,
        handoff_workspace.used,HANDOFF_TRIAL,"xor-component",0,0);
    if(reason) return reason;
    if(!handoff_result_n) return "missing-result";
    if(!handoff_equal(handoff_expected,handoff_result,sizeof(handoff_result))) return "wrong-result";
    return 0;
}
static efs_rc handoff_create_binding(const char *path) {
    efs_info info;
    efs_rc rc=efs_stat(&fs,0,0,path,&info);
    if(!rc) {
        if(info.kind!=EFS_FILE) return EFS_KIND;
        rc=efs_unlink(&fs,path);
    } else if(rc==EFS_MISSING) rc=EFS_OK;
    if(!rc) rc=efs_create(&fs,path,EFS_FILE);
    return rc;
}
static const char *handoff_publish(void) {
    efs_rc rc=efs_begin(&fs,"/");
    if(rc) return "publication-unavailable";
    rc=efs_create(&fs,"/system",EFS_DIR);
    if(!rc || rc==EFS_EXISTS) rc=handoff_create_binding(HANDOFF_ACTIVE_MANIFEST);
    if(!rc) rc=efs_replace(&fs,HANDOFF_ACTIVE_MANIFEST,handoff_workspace.manifest,
                            handoff_workspace.manifest_size);
    if(!rc) rc=handoff_create_binding(HANDOFF_ACTIVE);
    if(!rc) rc=efs_stream_begin(&fs,HANDOFF_ACTIVE,handoff_workspace.used);
    if(!rc) rc=efs_stream_push(&fs,handoff_workspace.artifact,handoff_workspace.used);
    if(!rc) rc=efs_stream_finish(&fs);
    if(!rc) rc=efs_commit(&fs,0,0);
    efs_discard(&fs);
    if(!efs_generation(&fs)) return "publication-unknown";
    return rc?"not-published":0;
}
static const char *handoff_artifact_hash(uint8_t digest[HANDOFF_SHA_BYTES]) {
    tw_hash(handoff_workspace.artifact,handoff_workspace.used,digest);
    return handoff_equal(digest,handoff_workspace.manifest,HANDOFF_SHA_BYTES)?0:"artifact-digest";
}
static const char *handoff_verify(uint8_t digest[HANDOFF_SHA_BYTES]) {
    if(!handoff_workspace.manifest_size) return "no-sealed-workspace";
    const char *reason=handoff_artifact_hash(digest);
    if(reason) return reason;
    for(unsigned i=0;i<HANDOFF_INPUTS;i++)
        if(!handoff_equal(handoff_workspace.input_hash[i],
                          handoff_workspace.manifest+(i+1)*HANDOFF_SHA_BYTES,HANDOFF_SHA_BYTES))
            return "input-digest";
    return 0;
}
static void handoff_trial(void) {
    uint8_t digest[HANDOFF_SHA_BYTES];
    const char *reason=handoff_verify(digest);
    if(!reason) reason=handoff_test();
    if(!reason) reason=handoff_publish();
    if(reason) handoff_refuse(reason);
    else handoff_digest("EIDOLON_HANDOFF_PROMOTED",digest);
    handoff_clear();
}
static efs_rc handoff_active_manifest(uint8_t manifest[HANDOFF_MANIFEST_MAX],unsigned *n) {
    uint64_t lease=0;
    efs_info info;
    efs_rc rc=efs_lease_open(&fs,HANDOFF_ACTIVE_MANIFEST,&lease,&info);
    if(rc) return rc;
    if(info.size<=HANDOFF_MANIFEST_HEAD || info.size>HANDOFF_MANIFEST_MAX ||
       !handoff_file(lease,manifest,(unsigned)info.size)) rc=EFS_FORMAT;
    if(efs_lease_close(&fs,lease)!=EFS_OK) rc=EFS_IO;
    if(!rc) *n=(unsigned)info.size;
    return rc;
}
static void handoff_status(void) {
    uint8_t manifest[HANDOFF_MANIFEST_MAX];
    unsigned n=0;
    const efs_rc rc=handoff_active_manifest(manifest,&n);
    if(rc==EFS_MISSING) serial_write("EIDOLON_HANDOFF_ACTIVE none\n");
    else if(rc) handoff_refuse("active-manifest");
    else handoff_digest("EIDOLON_HANDOFF_ACTIVE",manifest);
}
static void handoff_confirmed(void) {
    if(handoff_workspace.manifest_size) { handoff_refuse("sealed-workspace-pending"); return; }
    const uint64_t generation=efs_generation(&fs);
    if(handoff_active_manifest(handoff_workspace.manifest,&handoff_workspace.manifest_size)) {
        handoff_refuse("active-manifest"); return;
    }
    uint64_t lease=0;
    efs_info info;
    const char *reason="active-artifact";
    uint8_t digest[HANDOFF_SHA_BYTES];
    if(efs_lease_open(&fs,HANDOFF_ACTIVE,&lease,&info)==EFS_OK) {
        if(efs_generation(&fs)==generation && info.size<=sizeof(handoff_workspace.artifact) &&
           handoff_file(lease,handoff_workspace.artifact,(unsigned)info.size)) {
            handoff_workspace.used=(unsigned)info.size;
            reason=handoff_artifact_hash(digest);
            if(!reason) reason=handoff_test();
        }
        if(efs_lease_close(&fs,lease)!=EFS_OK) reason="storage-error";
    }
    if(reason) handoff_refuse(reason);
    else handoff_digest("EIDOLON_HANDOFF_CONFIRMED",digest);
    handoff_clear();
}
static int handoff_operand(const char *args,char path[GU_ARG_BYTES_MAX+1]) {
    if(!handoff_word(&args,path)) return 0;
    while(*args==' ') ++args;
    return !*args;
}
static void handoff_compare(const char *args) {
    char path[GU_ARG_BYTES_MAX+1];
    if(!handoff_operand(args,path)) { handoff_refuse("compare-path"); return; }
    uint8_t digest[HANDOFF_SHA_BYTES];
    const char *reason=handoff_verify(digest);
    if(reason) { handoff_refuse(reason); return; }
    uint64_t lease=0;
    efs_info info;
    if(efs_lease_open(&fs,path,&lease,&info)!=EFS_OK) { handoff_refuse("reference-unavailable"); return; }
    if(info.size!=handoff_workspace.used) reason="different-bytes";
    static uint8_t data[EI_DATA];
    for(unsigned off=0;!reason && off<handoff_workspace.used;) {
        unsigned n=handoff_workspace.used-off;
        if(n>sizeof(data)) n=sizeof(data);
        if(!elf_check_read(&lease,off,data,n)) reason="reference-unavailable";
        else if(!handoff_equal(data,handoff_workspace.artifact+off,n)) reason="different-bytes";
        off+=n;
    }
    if(efs_lease_close(&fs,lease)!=EFS_OK) reason="storage-error";
    if(reason) handoff_refuse(reason);
    else handoff_digest("EIDOLON_HANDOFF_MATCHED",digest);
}
static void handoff_run_sealed(void) {
    uint8_t digest[HANDOFF_SHA_BYTES];
    const char *reason=handoff_verify(digest);
    if(reason) { handoff_refuse(reason); return; }
    if(handoff_workspace.input_generation!=efs_generation(&fs)) { handoff_refuse("stale-input"); return; }
    uint64_t lease[HANDOFF_INPUTS]={0};
    efs_info info;
    if(efs_lease_open(&fs,handoff_workspace.trial_input,&lease[0],&info)!=EFS_OK) {
        handoff_refuse("input-unavailable");
        return;
    }
    if(handoff_workspace.input_generation!=efs_generation(&fs)) reason="stale-input";
    if(!reason) reason=handoff_execute(handoff_read_span,handoff_workspace.artifact,
        handoff_workspace.used,HANDOFF_RUN_SEALED,"sealed-candidate",lease,0);
    if(lease[0] && efs_lease_close(&fs,lease[0])!=EFS_OK) reason="storage-error";
    if(reason) handoff_refuse(reason);
    else handoff_digest("EIDOLON_HANDOFF_RAN",digest);
}
/* Create every directory above PATH (under /work) in the open draft. */
static efs_rc handoff_parents(const char *path,size_t n) {
    char dir[EFS_PATH];
    efs_rc rc=EFS_OK;
    for(size_t i=6;!rc && i<n;i++) {
        if(path[i]!='/') continue;
        bytes(dir,path,i);
        dir[i]=0;
        rc=efs_create(&fs,dir,EFS_DIR);
        if(rc==EFS_EXISTS) rc=EFS_OK;
    }
    return rc;
}
/* Workbench W2: keep a sealed build as a named program. The verified
   artifact goes to PATH and its manifest (artifact and input digests, then
   the build's text) to PATH.manifest, in one generation, creating PATH's
   directories under /work. Unlike trial it runs no oracle: keeping says
   which bytes were built from which inputs, not that they are right. */
static void handoff_keep(const char *args) {
    char path[GU_ARG_BYTES_MAX+1], manifest[GU_ARG_BYTES_MAX+1+9];
    if(!handoff_operand(args,path)) { handoff_refuse("keep-path"); return; }
    size_t n=0;
    while(path[n]) ++n;
    if(n+9>=EFS_PATH || path[n-1]=='/') { handoff_refuse("keep-path"); return; }
    bytes(manifest,path,n);
    bytes(manifest+n,".manifest",10);
    uint8_t digest[HANDOFF_SHA_BYTES];
    const char *reason=handoff_verify(digest);
    if(reason) { handoff_refuse(reason); return; }
    efs_rc rc=efs_begin(&fs,"/");
    if(rc) { handoff_refuse("publication-unavailable"); return; }
    rc=handoff_parents(path,n);
    if(!rc) rc=handoff_create_binding(manifest);
    if(!rc) rc=efs_replace(&fs,manifest,handoff_workspace.manifest,handoff_workspace.manifest_size);
    if(!rc) rc=handoff_create_binding(path);
    if(!rc) rc=efs_stream_begin(&fs,path,handoff_workspace.used);
    if(!rc) rc=efs_stream_push(&fs,handoff_workspace.artifact,handoff_workspace.used);
    if(!rc) rc=efs_stream_finish(&fs);
    if(!rc) rc=efs_commit(&fs,0,0);
    efs_discard(&fs);
    if(!efs_generation(&fs)) { handoff_refuse("publication-unknown"); return; }
    if(rc) { handoff_refuse(rc==EFS_KIND?"keep-path":"not-published"); return; }
    serial_write("EIDOLON_HANDOFF_KEPT path=");
    serial_write(path);
    handoff_digest("",digest);
    handoff_clear();
}
/* Workbench W1: put a host file into /work from the console, for
   tools/workbench.py import. `put begin /work/PATH SIZE`, then
   `put data HEX` lines, then `put end SHA256`: the bytes are checked
   against the size and digest and published in one generation, creating
   PATH's directories. Nothing reaches the volume before `put end`. */
enum { PUT_MAX=1024*1024 };
static struct {
    char path[GU_ARG_BYTES_MAX+1];
    unsigned size, used, open;
    uint8_t data[PUT_MAX];
} put_file;
static void put_refuse(const char *reason) {
    serial_write("EIDOLON_PUT_REFUSED reason=");
    serial_write(reason);
    serial_write("\n");
}
static int put_nibble(char c) {
    if(c>='0' && c<='9') return c-'0';
    if(c>='a' && c<='f') return c-'a'+10;
    return -1;
}
static void put_command(const char *args) {
    while(*args==' ') ++args;
    if(prefix(args,"begin ")) {
        const char *rest=args+6;
        put_file.open=0;
        if(!handoff_word(&rest,put_file.path)) { put_refuse("path"); return; }
        while(*rest==' ') ++rest;
        uint64_t size=0;
        if(!*rest) { put_refuse("size"); return; }
        for(;*rest>='0' && *rest<='9';++rest) {
            size=size*10+(uint64_t)(*rest-'0');
            if(size>PUT_MAX) break;
        }
        if(*rest || size>PUT_MAX) { put_refuse("size"); return; }
        put_file.size=(unsigned)size;
        put_file.used=0;
        put_file.open=1;
        serial_write("EIDOLON_PUT_READY\n");
    } else if(prefix(args,"data ")) {
        const char *h=args+5;
        if(!put_file.open) { put_refuse("not-open"); return; }
        for(;h[0] && h[1];h+=2) {
            const int a=put_nibble(h[0]), b=put_nibble(h[1]);
            if(a<0 || b<0 || put_file.used>=put_file.size) {
                put_file.open=0; put_refuse(a<0 || b<0?"hex":"too-long"); return;
            }
            put_file.data[put_file.used++]=(uint8_t)(a*16+b);
        }
        if(*h) { put_file.open=0; put_refuse("hex"); return; }
        serial_write("EIDOLON_PUT_OK\n");
    } else if(prefix(args,"end ")) {
        const char *h=args+4;
        uint8_t want[HANDOFF_SHA_BYTES], got[HANDOFF_SHA_BYTES];
        if(!put_file.open) { put_refuse("not-open"); return; }
        put_file.open=0;
        for(unsigned i=0;i<HANDOFF_SHA_BYTES;i++,h+=2) {
            const int a=put_nibble(h[0]), b=a<0?-1:put_nibble(h[1]);
            if(a<0 || b<0) { put_refuse("digest"); return; }
            want[i]=(uint8_t)(a*16+b);
        }
        if(*h) { put_refuse("digest"); return; }
        if(put_file.used!=put_file.size) { put_refuse("short"); return; }
        tw_hash(put_file.data,put_file.used,got);
        if(!handoff_equal(want,got,sizeof(got))) { put_refuse("different-digest"); return; }
        size_t n=0;
        while(put_file.path[n]) ++n;
        efs_rc rc=efs_begin(&fs,"/");
        if(rc) { put_refuse("publication-unavailable"); return; }
        rc=handoff_parents(put_file.path,n);
        if(!rc) rc=handoff_create_binding(put_file.path);
        if(!rc && put_file.used) {
            rc=efs_stream_begin(&fs,put_file.path,put_file.used);
            if(!rc) rc=efs_stream_push(&fs,put_file.data,put_file.used);
            if(!rc) rc=efs_stream_finish(&fs);
        }
        if(!rc) rc=efs_commit(&fs,0,0);
        efs_discard(&fs);
        if(!efs_generation(&fs)) { put_refuse("publication-unknown"); return; }
        if(rc) { put_refuse(rc==EFS_KIND?"path":"not-published"); return; }
        serial_write("EIDOLON_PUT_DONE path=");
        serial_write(put_file.path);
        serial_write(" size=");
        serial_hex(put_file.used);
        serial_write(" generation=");
        serial_hex(efs_generation(&fs));
        serial_write("\n");
    } else serial_write("usage: put begin /work/PATH SIZE | put data HEX | put end SHA256\n");
}
static void handoff_command(const char *args) {
    while(*args==' ') ++args;
    const char *fenced=maintenance_fenced();
    if(fenced) handoff_refuse(fenced);
    else if(prefix(args,"build --compiler ")) handoff_build(args+17,1);
    else if(prefix(args,"build ")) handoff_build(args+6,0);
    else if(prefix(args,"compare ")) handoff_compare(args+8);
    else if(equals(args,"run-sealed")) handoff_run_sealed();
    else if(prefix(args,"keep ")) handoff_keep(args+5);
    else if(equals(args,"trial")) handoff_trial();
    else if(equals(args,"status")) handoff_status();
    else if(equals(args,"run")) handoff_confirmed();
    else if(equals(args,"discard")) {
        handoff_clear();
        serial_write("EIDOLON_HANDOFF_DISCARDED\n");
    } else serial_write("usage: handoff build [--compiler] BUILDER.ELF SOURCE INPUT | compare REF | run-sealed | keep /work/PATH | trial | run | status | discard\n");
}
