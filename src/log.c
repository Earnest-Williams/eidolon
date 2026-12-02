#include "log.h"
#include "clock.h"

static void zero(void *p,size_t n) {
    uint8_t *b=p;
    while(n--) *b++=0;
}
static void copy(void *to,const void *from,size_t n) {
    uint8_t *d=to; const uint8_t *s=from;
    while(n--) *d++=*s++;
}

void log_init(log_state *l,log_clock mono,log_clock wall,void *ctx) {
    zero(l,sizeof(*l));
    l->next=1; l->mono=mono; l->wall=wall; l->clock_ctx=ctx;
}

static void open_entry(log_state *l,unsigned subsystem,unsigned level) {
    zero(&l->open,sizeof(l->open));
    l->open.subsystem=(uint8_t)(subsystem<LOG_SUBSYSTEMS?subsystem:LOG_KERNEL);
    l->open.level=(uint8_t)(level<=LOG_ERROR?level:LOG_INFO);
    l->open_used=0;
}
static void commit(log_state *l) {
    log_entry *e=&l->ring[(l->next-1)%LOG_ENTRIES];
    l->open.seq=l->next++;
    l->open.mono_ns=l->mono?l->mono(l->clock_ctx):0;
    l->open.wall_ns=l->wall?l->wall(l->clock_ctx):0;
    l->open.len=(uint8_t)l->open_used;
    copy(e,&l->open,sizeof(*e));
    const unsigned subsystem=l->open.subsystem, level=l->open.level;
    open_entry(l,subsystem,level);
    if(l->sink) l->sink(e,l->sink_ctx);
}
void log_set_sink(log_state *l,log_sink sink,void *ctx) { l->sink=sink; l->sink_ctx=ctx; }

void log_begin(log_state *l,unsigned subsystem,unsigned level) {
    if(l->depth++) return;
    open_entry(l,subsystem,level);
}
void log_byte(log_state *l,uint8_t c) {
    if(!l->depth || c=='\r') return;
    if(c=='\n') { commit(l); return; }
    if(l->open_used==LOG_TEXT) { l->open.flags|=LOG_TRUNCATED; return; }
    l->open.text[l->open_used++]=(char)(c<0x20 || c==0x7f?'?':c);
}
void log_end(log_state *l) {
    if(!l->depth || --l->depth) return;
    if(l->open_used) commit(l); /* an unterminated final line still counts */
}
void log_text(log_state *l,unsigned subsystem,unsigned level,const char *s) {
    log_begin(l,subsystem,level);
    while(*s) log_byte(l,(uint8_t)*s++);
    log_byte(l,'\n');
    log_end(l);
}

uint64_t log_first(const log_state *l) {
    return l->next>LOG_ENTRIES?l->next-LOG_ENTRIES:1;
}
const log_entry *log_get(const log_state *l,uint64_t seq) {
    if(!seq || seq>=l->next || seq<log_first(l)) return 0;
    return &l->ring[(seq-1)%LOG_ENTRIES];
}

const char *log_subsystem_name(unsigned s) {
    static const char *const names[LOG_SUBSYSTEMS]={"kernel","clock","entropy","storage","receipts",
                                                    "console","keyboard","display","log"};
    return s<LOG_SUBSYSTEMS?names[s]:"kernel";
}
const char *log_level_name(unsigned l) {
    static const char *const names[]={"debug","info","warn","error"};
    return l<=LOG_ERROR?names[l]:"info";
}

typedef struct { char *out; size_t cap, n; int full; } sink;
static void emit(sink *s,const char *p,size_t n) {
    for(size_t i=0;i<n;i++) {
        if(s->n==s->cap) { s->full=1; return; }
        s->out[s->n++]=p[i];
    }
}
static void text(sink *s,const char *p) {
    size_t n=0;
    while(p[n]) ++n;
    emit(s,p,n);
}
static void decimal(sink *s,uint64_t v,unsigned width) {
    char d[20];
    unsigned n=0;
    do { d[n++]=(char)('0'+v%10); v/=10; } while(v || n<width);
    while(n) emit(s,&d[--n],1);
}
static void hex(sink *s,uint64_t v) {
    static const char digits[]="0123456789abcdef";
    for(unsigned i=16;i--;) emit(s,&digits[(v>>(4*i))&15],1);
}

size_t log_format(const log_entry *e,uint64_t boot,char *out,size_t cap) {
    sink s={out,cap,0,0};
    text(&s,"boot="); hex(&s,boot);
    text(&s," seq="); decimal(&s,e->seq,1);
    text(&s," mono="); decimal(&s,e->mono_ns/UINT64_C(1000000000),1);
    text(&s,"."); decimal(&s,e->mono_ns%UINT64_C(1000000000),9);
    text(&s," wall=");
    if(e->wall_ns) {
        clk_civil c;
        clk_civil_from_unix((int64_t)(e->wall_ns/UINT64_C(1000000000)),&c,0,0);
        decimal(&s,(uint64_t)c.year,4); text(&s,"-"); decimal(&s,c.month,2); text(&s,"-");
        decimal(&s,c.day,2); text(&s,"T"); decimal(&s,c.hour,2); text(&s,":");
        decimal(&s,c.minute,2); text(&s,":"); decimal(&s,c.second,2); text(&s,"Z");
    } else text(&s,"unknown");
    text(&s," "); text(&s,log_subsystem_name(e->subsystem));
    text(&s,"."); text(&s,log_level_name(e->level)); text(&s," ");
    emit(&s,e->text,e->len);
    if(e->flags&LOG_TRUNCATED) text(&s," [truncated]");
    text(&s,"\n");
    return s.full?0:s.n;
}

size_t log_persist(const char *old,size_t n,const log_state *l,uint64_t after,uint64_t boot,
                   char *out,size_t cap,uint64_t *last) {
    char line[LOG_TEXT+160];
    /* Ignore an unterminated tail; it cannot be a whole line. */
    while(n && old[n-1]!='\n') --n;
    /* Keep only new lines that fit, newest first. */
    uint64_t first=after+1;
    if(first<log_first(l)) first=log_first(l);
    size_t fresh=0;
    uint64_t from=l->next;
    for(uint64_t seq=l->next;seq-->first;) {
        const size_t len=log_format(log_get(l,seq),boot,line,sizeof(line));
        if(!len || fresh+len>cap) break;
        fresh+=len; from=seq;
    }
    /* Then the newest whole lines of the old log that still fit. */
    size_t start=0;
    while(n-start>cap-fresh) {
        while(start<n && old[start]!='\n') ++start;
        if(start<n) ++start;
    }
    size_t at=n-start;
    copy(out,old+start,at);
    for(uint64_t seq=from;seq<l->next;seq++) {
        const size_t len=log_format(log_get(l,seq),boot,out+at,cap-at);
        at+=len;
    }
    *last=from<l->next?l->next-1:after;
    return at;
}
