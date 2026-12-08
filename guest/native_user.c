#include "native_user.h"

_Static_assert(offsetof(en_jump,mxcsr)==64 && offsetof(en_jump,x87_control)==68,
               "x86-64 native jump layout");
static volatile gu_mail *current_mail(void) {
    uintptr_t sp;
    __asm__ volatile("mov %%rsp,%0":"=r"(sp));
    if(sp>=GU_THREAD_BASE && sp<GU_THREAD_BASE+GU_EXTRA_THREADS*GU_THREAD_STRIDE)
        return (volatile gu_mail *)(sp&~(uintptr_t)(GU_THREAD_STRIDE-1));
    return (volatile gu_mail *)(uintptr_t)GU_MAIL;
}

uint64_t en_call(uint64_t op,uint64_t a,uint64_t b,uint64_t c) {
    __asm__ volatile("int $0x80":"+a"(op):"D"(a),"S"(b),"d"(c):"cc","memory");
    return op;
}
uint64_t en_model_submit(const void *request,size_t n) {
    if(!request || !n || n>GU_MODEL_PROMPT_MAX) return 0;
    volatile gu_mail *const mailbox=current_mail();
    const unsigned char *bytes=request;
    for(size_t i=0;i<n;i++) mailbox->q.bytes[i]=bytes[i];
    mailbox->q.n=(unsigned)n;
    return en_call(GU_MODEL_COMPLETE,0,0,0);
}
int en_model_read(size_t offset,void *result,size_t n) {
    if((!result && n) || n>EI_DATA) return 0;
    if(!en_call(GU_MODEL_READ,offset,n,0)) return 0;
    const volatile gu_mail *const mailbox=current_mail();
    if(mailbox->q.n!=n) return 0;
    unsigned char *bytes=result;
    for(size_t i=0;i<n;i++) bytes[i]=mailbox->q.bytes[i];
    return 1;
}
uint64_t en_tool_submit(unsigned kind,const char pin[GU_TOOL_PIN_BYTES],const char *profile,
                        unsigned seconds,const void *patch,size_t size) {
    if(!pin || !profile || !seconds || seconds>GU_TOOL_MAX_SECONDS ||
       kind<GU_TOOL_LUB_TEST || kind>GU_TOOL_BOOT || (!patch && size) || size>GU_TOOL_PATCH_MAX)
        return 0;
    unsigned name=0;
    while(name<=GU_TOOL_NAME_MAX && profile[name]) ++name;
    if(!name || name>GU_TOOL_NAME_MAX) return 0;
    volatile gu_mail *const m=current_mail();
    m->q.bytes[0]=(unsigned char)kind;
    m->q.bytes[1]=(unsigned char)name;
    for(unsigned i=0;i<4;i++) m->q.bytes[2+i]=(unsigned char)(seconds>>(i*8));
    for(unsigned i=0;i<GU_TOOL_PIN_BYTES;i++) m->q.bytes[6+i]=(unsigned char)pin[i];
    for(unsigned i=0;i<name;i++) m->q.bytes[GU_TOOL_HEADER+i]=(unsigned char)profile[i];
    m->q.n=GU_TOOL_HEADER+name;
    const uint64_t id=en_call(GU_TOOL_SUBMIT,GU_TOOL_BEGIN,0,0);
    if(!id) return 0;
    const unsigned char *p=patch;
    while(size) {
        const unsigned n=size>EI_DATA?EI_DATA:(unsigned)size;
        for(unsigned i=0;i<n;i++) m->q.bytes[i]=p[i];
        m->q.n=n;
        if(en_call(GU_TOOL_SUBMIT,GU_TOOL_APPEND,0,0)!=id) {
            en_tool_close(id);
            return 0;
        }
        p+=n;
        size-=n;
    }
    m->q.n=0;
    if(en_call(GU_TOOL_SUBMIT,GU_TOOL_SEND,0,0)==id) return id;
    en_tool_close(id);
    return 0;
}
unsigned en_tool_read(uint64_t id,uint64_t offset,void *out,size_t size,size_t *got) {
    if(!got || (!out && size) || size>EI_DATA || offset==UINT64_MAX) return GU_TOOL_BAD_REQUEST;
    *got=0;
    volatile gu_mail *const m=current_mail();
    const unsigned status=(unsigned)en_call(GU_TOOL_READ,id,offset,size);
    if(status<GU_TOOL_OK || status>GU_TOOL_UNAVAILABLE || m->q.n>size) return status;
    unsigned char *dest=out;
    for(unsigned i=0;i<m->q.n;i++) dest[i]=m->q.bytes[i];
    *got=m->q.n;
    return status;
}
void en_tool_close(uint64_t id) {
    (void)en_call(GU_TOOL_READ,id,UINT64_MAX,0);
}
int en_write(const void *data,size_t n) {
    volatile gu_mail *const mailbox=current_mail();
    if((!data && n) || n>GU_CONSOLE_BYTES) return 0;
    const unsigned char *p=data;
    for(size_t at=0;at<n;) {
        unsigned take=n-at>EI_DATA?EI_DATA:(unsigned)(n-at);
        for(unsigned i=0;i<take;i++) mailbox->q.bytes[i]=p[at+i];
        mailbox->q.n=take;
        if(en_call(GU_OUTPUT,0,0,0)) return 0;
        at+=take;
    }
    return 1;
}
int en_line(char out[GU_LINE_BYTES],unsigned prompt) {
    volatile gu_mail *const mailbox=current_mail();
    if(!out) return -1;
    uint64_t n=en_call(GU_LINE,prompt,0,0);
    /* The resident reader terminates even a rejected line. Retain its
       bounded prefix so the REPL can recognise and drain a paste header. */
    if(n==GU_LINE_BYTES) {
        for(unsigned i=0;i<GU_LINE_BYTES-1;i++) out[i]=(char)mailbox->q.bytes[i];
        out[GU_LINE_BYTES-1]=0;
        return -1;
    }
    if(n>GU_LINE_BYTES) { out[0]=0; return -2; }
    for(unsigned i=0;i<n;i++) out[i]=(char)mailbox->q.bytes[i];
    out[n]=0;
    return (int)n;
}
int en_health(gu_health *out) {
    volatile gu_mail *const mailbox=current_mail();
    if(!out || en_call(GU_HEALTH_INIT,0,0,0)!=1) return 0;
    unsigned char *p=(unsigned char *)out;
    const volatile unsigned char *m=(const volatile unsigned char *)&mailbox->health;
    for(size_t i=0;i<sizeof(*out);i++) p[i]=m[i];
    return 1;
}
int en_startup(uint64_t record,gu_startup *out) {
    if(!record || !out) return 0;
    const unsigned char *src=(const unsigned char *)(uintptr_t)record;
    volatile unsigned char *dst=(volatile unsigned char *)out;
    for(size_t i=0;i<sizeof(*out);i++) dst[i]=src[i];
    return out->version==GU_LAUNCH_VERSION && out->argc<=GU_ARG_COUNT_MAX &&
           out->ncaps<=GU_LAUNCH_CAPS_MAX && (out->argc || !out->argv) &&
           (out->ncaps || !out->caps);
}
int en_cap(const gu_startup *s,uint64_t kind,uint64_t *handle) {
    if(!s || !handle || !s->caps || s->ncaps>GU_LAUNCH_CAPS_MAX) return 0;
    const volatile gu_cap *caps=(const volatile gu_cap *)(uintptr_t)s->caps;
    for(unsigned i=0;i<s->ncaps;i++)
        if(caps[i].kind==kind) { *handle=caps[i].handle; return 1; }
    return 0;
}
int en_cap_read(uint64_t handle,uint64_t offset,void *out,size_t n,size_t *got) {
    volatile gu_mail *const mailbox=current_mail();
    if(got) *got=0;
    if(!handle || !out || !n || n>EI_DATA) return 0;
    if(!en_call(GU_CAP_READ,handle,offset,n)) return 0;
    const uint64_t read=mailbox->q.n;
    if(read>n) return 0;
    const volatile unsigned char *m=mailbox->q.bytes;
    unsigned char *p=out;
    for(size_t i=0;i<read;i++) p[i]=m[i];
    if(got) *got=(size_t)read;
    return 1;
}
static int dir_operand(volatile gu_mail *mailbox,const char *path,size_t n) {
    if((!path && n) || n>=EI_PATH) return 0;
    for(size_t i=0;i<n;i++) mailbox->q.bytes[i]=(unsigned char)path[i];
    mailbox->q.n=(unsigned)n;
    return 1;
}
int en_dir_entry(uint64_t dir,const char *path,size_t n,uint64_t index,gu_dir_entry *out) {
    volatile gu_mail *const mailbox=current_mail();
    if(!dir || !out || !dir_operand(mailbox,path,n)) return 0;
    if(!en_call(GU_DIR_ENTRY,dir,index,0) || mailbox->q.n!=sizeof(*out)) return 0;
    const volatile unsigned char *m=mailbox->q.bytes;
    unsigned char *p=(unsigned char *)out;
    for(size_t i=0;i<sizeof(*out);i++) p[i]=m[i];
    return out->name_length<=GU_DIR_NAME_MAX;
}
uint64_t en_dir_open(uint64_t dir,const char *path,size_t n) {
    volatile gu_mail *const mailbox=current_mail();
    if(!dir || !n || !dir_operand(mailbox,path,n)) return 0;
    return en_call(GU_DIR_OPEN,dir,0,0);
}
int en_cap_close(uint64_t handle) {
    return handle && en_call(GU_CAP_CLOSE,handle,0,0)==1;
}
int en_cap_write(uint64_t handle,uint64_t offset,const void *data,size_t n,int at) {
    volatile gu_mail *const mailbox=current_mail();
    if(!handle || (!data && n) || n>EI_DATA) return 0;
    const unsigned char *p=data;
    for(size_t i=0;i<n;i++) mailbox->q.bytes[i]=p[i];
    mailbox->q.n=(unsigned)n;
    return en_call(GU_CAP_WRITE,handle,offset,at?GU_WRITE_AT:GU_WRITE_REPLACE)==1;
}
static _Noreturn void thread_bootstrap(uint64_t arg,void (*entry)(uint64_t)) {
    entry(arg);
    (void)en_call(GU_THREAD_EXIT,0,0,0);
    en_exit(30);
}
uint64_t en_thread_start(void (*entry)(uint64_t),uint64_t arg) {
    if(!entry) return 0;
    return en_call(GU_THREAD_START,(uintptr_t)thread_bootstrap,arg,(uintptr_t)entry);
}
uint64_t en_spawn(const gu_spawn_request *request) {
    volatile gu_mail *const mailbox=current_mail();
    if(!request) return 0;
    const uint8_t *src=(const uint8_t *)request;
    for(unsigned i=0;i<sizeof(*request);i++) mailbox->q.bytes[i]=src[i];
    return en_call(GU_SPAWN,0,0,0);
}
unsigned en_child_wait(uint64_t handle,unsigned timeout_ms,gu_child_status *status) {
    volatile gu_mail *const mailbox=current_mail();
    if(!handle || !status) return GU_CHILD_REFUSED;
    const uint64_t result=en_call(GU_CHILD_WAIT,handle,timeout_ms,0);
    if(result==GU_CHILD_COMPLETE) {
        uint8_t *out=(uint8_t *)status;
        for(unsigned i=0;i<sizeof(*status);i++) out[i]=mailbox->q.bytes[i];
    }
    return result<=GU_CHILD_COMPLETE?(unsigned)result:GU_CHILD_REFUSED;
}
int en_child_end(uint64_t handle) { return en_call(GU_CHILD_END,handle,0,0)!=0; }
int en_child_close(uint64_t handle) { return en_call(GU_CHILD_CLOSE,handle,0,0)!=0; }
int en_storage(const ei_request *q,ei_reply *r) {
    volatile gu_mail *const mailbox=current_mail();
    if(!q || !r || q->n>EI_DATA) return 0;
    const unsigned char *in=(const unsigned char *)q;
    volatile unsigned char *buf=(volatile unsigned char *)mailbox;
    unsigned char *out=(unsigned char *)r;
    for(size_t i=0;i<sizeof(*q);i++) buf[i]=in[i];
    if(en_call(GU_SERVICE,0,0,0)) return 0;
    for(size_t i=0;i<sizeof(*r);i++) out[i]=buf[i];
    return r->n<=EI_DATA;
}
int en_clock(unsigned which,gu_time *out) {
    volatile gu_mail *const mailbox=current_mail();
    if(!out || !en_call(GU_CLOCK,which,0,0)) return 0;
    const volatile unsigned char *m=mailbox->q.bytes;
    unsigned char *p=(unsigned char *)out;
    for(size_t i=0;i<sizeof(*out);i++) p[i]=m[i];
    return 1;
}
int en_random(void *out,size_t n) {
    volatile gu_mail *const mailbox=current_mail();
    if(!out || n>GU_RANDOM_MAX || !en_call(GU_RANDOM,n,0,0)) return 0;
    unsigned char *p=out;
    volatile unsigned char *m=mailbox->q.bytes;
    for(size_t i=0;i<n;i++) { p[i]=m[i]; m[i]=0; }
    return 1;
}
int en_key_capture(int on) { return !!en_call(GU_KEY,GU_KEY_CAPTURE,on?1:0,0); }
int en_key_next(unsigned wait_ms,gu_key *out) {
    volatile gu_mail *const mailbox=current_mail();
    if(!out || wait_ms>GU_KEY_WAIT_MAX || !en_call(GU_KEY,GU_KEY_NEXT,wait_ms,0)) return 0;
    const volatile unsigned char *m=mailbox->q.bytes;
    unsigned char *p=(unsigned char *)out;
    for(size_t i=0;i<sizeof(*out);i++) p[i]=m[i];
    return 1;
}
int en_key_layout(void) { return (int)en_call(GU_KEY,GU_KEY_LAYOUT,0,0); }
void *en_map(uint64_t at,size_t n) {
    return en_call(GU_VM_MAP,at,n,0)?(void *)(uintptr_t)at:0;
}
int en_unmap(void *p,size_t n) {
    return !!en_call(GU_VM_UNMAP,(uintptr_t)p,n,0);
}
_Noreturn void en_exit(unsigned status) {
    en_call(GU_EXIT,status,0,0);
    __builtin_trap();
}

/* Freestanding compiler fallbacks; no host C library is linked. */
void *memset(void *dst,int byte,size_t n) {
    volatile unsigned char *p=dst;
    for(size_t i=0;i<n;i++) p[i]=(unsigned char)byte;
    return dst;
}
void *memcpy(void *dst,const void *src,size_t n) {
    volatile unsigned char *p=dst;
    const unsigned char *q=src;
    for(size_t i=0;i<n;i++) p[i]=q[i];
    return dst;
}
void *memmove(void *dst,const void *src,size_t n) {
    if((uintptr_t)dst<=(uintptr_t)src) return memcpy(dst,src,n);
    volatile unsigned char *p=dst;
    const unsigned char *q=src;
    while(n) { --n; p[n]=q[n]; }
    return dst;
}
int memcmp(const void *a,const void *b,size_t n) {
    const unsigned char *p=a,*q=b;
    for(size_t i=0;i<n;i++) if(p[i]!=q[i]) return p[i]<q[i]?-1:1;
    return 0;
}
