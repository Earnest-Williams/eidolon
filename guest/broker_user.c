#include "broker.h"

static volatile b_message *const m=(volatile b_message *)(uintptr_t)GU_MAIL;
static uint64_t call(uint64_t op) {
    __asm__ volatile("int $0x80" : "+a"(op) :: "memory","cc"); return op;
}
#if B_IMAGE==0
static void out(const char *s) {
    unsigned i=0;
    while(s[i] && i<GU_LINE_BYTES-1) { m->text[i]=s[i]; ++i; }
    m->text[i]=0; call(B_OUTPUT);
}
static void number(uint64_t n) {
    char s[24]; unsigned i=23; s[i]=0;
    do { s[--i]=(char)('0'+n%10); n/=10; } while(n);
    out(s+i);
}
static int eq(const char *a,const char *b) {
    while(*a && *a==*b) { ++a; ++b; }
    return *a==*b;
}
static char *word(char **p) {
    while(**p==' ') ++*p;
    char *s=*p;
    while(**p && **p!=' ') ++*p;
    if(**p) *(*p)++=0;
    return s;
}
#ifdef B_FILES
static unsigned field(volatile char *out,const char *in,unsigned cap) {
    unsigned n=0;
    while(n<cap && in[n]) { out[n]=in[n]; ++n; }
    if(n<cap) out[n]=0;
    return n;
}
static void hex_data(const uint8_t *data,unsigned n) {
    const char hex[]="0123456789abcdef";
    for(unsigned at=0;at<n;) {
        char buf[129];
        unsigned i=0;
        while(at<n && i<128) {
            unsigned c=data[at++]; buf[i++]=hex[c>>4]; buf[i++]=hex[c&15];
        }
        buf[i]=0; out(buf);
    }
}
#endif
static unsigned decimal(const char *s) {
    unsigned n=0;
    while(*s) {
        if(*s<'0'||*s>'9'||n>6553) return 0;
        n=n*10+(unsigned)(*s++-'0');
    }
    return n<=65535?n:0;
}
#endif
__attribute__((section(".text.gu_entry"), noreturn))
void gu_entry(void) {
#if B_IMAGE!=0
    for(;;) {
        switch(m->op) {
        case B_FS_DISPATCH:
            call(B_STAGE);
            if(m->fault==B_AFTER) __asm__ volatile("ud2");
            break;
        case B_PROBE: m->value=43; m->rc=B_OK; break;
        case B_OPEN: case B_STAT: case B_CLOSE: m->rc=B_OK; break;
        case B_READ: m->rc=B_OK; if(B_IMAGE==3) ++m->value; break;
        case B_QUERY: m->rc=m->existing?B_OK:B_ABSENT; break;
        case B_ADD:
            if(m->existing) break;
#if B_IMAGE==2
            if(m->delta>65535 || UINT64_MAX-m->value<m->delta) { m->rc=B_LIMIT; break; }
#endif
            m->value+=m->delta;
            call(B_STAGE);
            if(m->rc!=B_OK) break;
            if(m->fault==B_BEFORE) __asm__ volatile("ud2");
            call(B_COMMIT);
            if(m->fault==B_AFTER && m->rc==B_OK) __asm__ volatile("ud2");
            break;
        default: m->rc=B_REFUSED; break;
        }
        call(B_REPLY);
    }
#else
    uint64_t handle=0,step=0;
    out("EIDOLON_BROKER_CLIENT ring3\n");
    for(;;) {
#ifndef B_MULTI
        out("broker> ");
#endif
        uint64_t n=call(B_LINE);
        if(n>=GU_LINE_BYTES) continue;
        char str[GU_LINE_BYTES],*p=str;
        for(unsigned i=0;i<=n;i++) str[i]=m->text[i];
        const char *verb=word(&p),*arg=word(&p),*arg2=word(&p),*arg3=word(&p);
        if(eq(verb,"quit")) { call(B_EXIT); for(;;) __asm__ volatile("pause"); }
        if(eq(verb,"alive")) { out("client step "); number(step); out(" handle "); number(handle); out("\n"); continue; }
#ifdef B_FILES
        if(eq(verb,"use")) { handle=decimal(arg); out("selected "); number(handle); out("\n"); continue; }
        m->op=eq(verb,"open")?B_OPEN:eq(verb,"read")?B_READ:eq(verb,"append")?B_ADD:
              eq(verb,"stat")?B_STAT:eq(verb,"close")?B_CLOSE:
              eq(verb,"query")?B_QUERY:eq(verb,"swap")?B_SWAP:0;
#else
        m->op=eq(verb,"open")?B_OPEN:eq(verb,"read")?B_READ:eq(verb,"add")?B_ADD:
              eq(verb,"query")?B_QUERY:eq(verb,"swap")?B_SWAP:0;
#endif
        if(eq(verb,"fresh") || eq(verb,"scope") || eq(verb,"resume")) {
            m->op=eq(verb,"fresh")?B_FRESH:eq(verb,"scope")?B_SCOPE:B_RESUME;
            m->n=0;
            if(m->op==B_RESUME) {
                unsigned i=0;
                while(i<=B_SCOPE_TEXT && arg[i]) { m->data[i]=(uint8_t)arg[i]; ++i; }
                m->n=i;
            }
            if((m->op!=B_RESUME && *arg) || *arg2) { out("refused 0\n"); continue; }
            call(B_REQUEST);
            if(m->rc!=B_OK) { out(m->rc==B_STORAGE?"storage 0\n":"refused 0\n"); continue; }
            char token[B_SCOPE_TEXT+1];
            unsigned i=0;
            while(i<m->n && i<B_SCOPE_TEXT) { token[i]=(char)m->data[i]; ++i; }
            token[i]=0;
            out("ok 0");
            if(i) { out(" "); out(token); }
            out("\n");
            continue;
        }
        if(!m->op) { out("unknown command\n"); continue; }
        const uint64_t op=m->op;
        m->handle=handle;
        m->id=op==B_SWAP?(eq(arg,"good")?2:eq(arg,"bad")?3:0):decimal(arg);
#ifdef B_FILES
        m->n=0;
        if(op==B_OPEN) field(m->path,arg,B_PATH);
        if(op==B_ADD) m->n=field((volatile char *)m->data,arg2,B_DATA);
        if(op==B_ADD && m->n==B_DATA && arg2[B_DATA]) { out("limit 0\n"); continue; }
        m->delta=op==B_READ?decimal(arg):0;
        if((op==B_READ && *arg && !m->delta && !eq(arg,"0")) ||
           (op==B_ADD && *arg3 && !eq(arg3,"before") && !eq(arg3,"after"))) {
            out("refused 0\n"); continue;
        }
#else
        m->delta=decimal(arg2);
#endif
        m->fault=eq(arg3,"before")?B_BEFORE:eq(arg3,"after")?B_AFTER:0;
        ++step;
        call(B_REQUEST);
        const uint64_t rc=m->rc,value=m->value;
        if(!rc && op==B_OPEN) handle=value;
#ifdef B_FILES
        if(!rc && op==B_CLOSE) handle=0;
        uint8_t got[B_DATA]; unsigned bytes=0;
        if(!rc && op==B_READ && m->n<=B_DATA) {
            bytes=(unsigned)m->n;
            for(unsigned i=0;i<bytes;i++) got[i]=m->data[i];
        }
#endif
        out(rc==B_OK?"ok":rc==B_ABSENT?"absent":rc==B_STALE?"stale":rc==B_CONFLICT?"conflict":
            rc==B_RETRY?"retry":rc==B_REFUSED?"refused":rc==B_STORAGE?"storage":rc==B_LIMIT?"limit":rc==B_RESYNC?"resync":"invalid"); out(" "); number(value);
#ifdef B_FILES
        if(bytes) { out(" "); hex_data(got,bytes); }
#endif
        out("\n");
    }
#endif
}
