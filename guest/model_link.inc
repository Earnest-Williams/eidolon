#include "model_wire.h"

enum { MODEL_COM=0x2f8, MODEL_REQUESTS=4, MODEL_LSR=5, MODEL_FIFO=16, MODEL_RX_STEP=128 };
enum { MODEL_WAITING=1, MODEL_FAILED, MODEL_REPLIED, MODEL_READING };

typedef struct {
    unsigned at,total,prefix,escape;
} model_send;

typedef struct {
    gu_sandbox *owner;
    gu_thread *thread;
    uint64_t sequence, deadline, started;
    unsigned state, reply_size, reply_at;
    model_send sending;
    mw_reader reader;
    uint8_t tx[MW_HEADER+MW_MAX_REQUEST+MW_CHECK];
    uint8_t rx[MW_HEADER+MW_MAX_REPLY+MW_CHECK];
    uint8_t reply[MW_MAX_REPLY];
} model_bus;

static model_bus model;
static model_send *model_out;
#ifdef EIDOLON_CONVERSATION
static model_send inbox_send;
static uint8_t inbox_tx[MW_HEADER+MW_INBOX_MAX+MW_CHECK];
static unsigned inbox_service(const mw_frame *,uint8_t *);
#endif
static unsigned model_initialized, model_shell_wait;
static uint64_t model_shell_next;

_Static_assert((unsigned)GU_MODEL_PROMPT_MAX<=EI_DATA && (unsigned)GU_MODEL_REPLY_MAX==MW_MAX_REPLY,
               "model bounds");
_Static_assert((unsigned)GU_MODEL_READ>(unsigned)GU_EVENT_LAUNCH,"model operation range");

/* Request IDs start from a random per-boot base in bits 32-61, so a reply
   that the host adapter delivers after an in-place reboot can never match a
   request from this boot. Each link (model, host tools) counts up from it. */
static uint64_t model_sequence_base(void) {
    const uint64_t base=klog_boot&UINT64_C(0x3fffffff00000000);
    return base?base:UINT64_C(1)<<32;
}

static void model_init(void) {
    if(model_initialized) return;
    model.sequence=model_sequence_base();
    x86_out8(MODEL_COM+3,0x03);
    x86_out8(MODEL_COM+1,0x00);
    x86_out8(MODEL_COM+3,0x83);
    x86_out8(MODEL_COM,0x01);
    x86_out8(MODEL_COM+1,0x00);
    x86_out8(MODEL_COM+3,0x03);
    x86_out8(MODEL_COM+2,0xc7);
    x86_out8(MODEL_COM+4,0x03);
    mw_reader_init(&model.reader,model.rx,sizeof(model.rx));
    model_initialized=1;
}

static void model_clear(void) {
    if(model.reply_size) clear(model.reply,model.reply_size);
    model.owner=0;
    model.thread=0;
    model.state=0;
    model.sending=(model_send){0};
    if(model_out==&model.sending) model_out=0;
    model.reply_size=model.reply_at=0;
}

static void model_cancel(const gu_sandbox *s) {
    if(model.owner==s) model_clear();
}

static int model_prepare_send(model_send *send,uint8_t *raw,unsigned kind,uint64_t id,unsigned n) {
    if(!mw_header(raw,kind,id,n)) return 0;
    unsigned count=MW_HEADER+n;
    uint32_t crc=UINT32_MAX;
    for(unsigned i=0;i<count;i++) crc=mw_crc_byte(crc,raw[i]);
    mw_put(raw+count,MW_CHECK,(uint32_t)~crc);
    *send=(model_send){.total=count+MW_CHECK,.prefix=1};
    return 1;
}

#ifdef EIDOLON_HOST_TOOLS
#include "tool_link.inc"
#endif

static void model_transmit(void) {
    if(!(x86_in8(MODEL_COM+MODEL_LSR)&0x20)) return;
    for(unsigned i=0;i<MODEL_FIFO;i++) {
        if(!model_out) {
#ifdef EIDOLON_CONVERSATION
            if(inbox_send.total) model_out=&inbox_send;
            else
#endif
#ifdef EIDOLON_HOST_TOOLS
            if(tool.sending.total) model_out=&tool.sending;
            else
#endif
            if(model.sending.total) model_out=&model.sending;
            else break;
        }
        model_send *s=model_out;
        unsigned byte;
        if(s->prefix) { byte=MW_DELIMITER; s->prefix=0; }
        else if(s->escape) { byte=s->escape; s->escape=0; }
        else if(s->at<s->total) {
            const uint8_t *raw=model.tx;
#ifdef EIDOLON_CONVERSATION
            if(s==&inbox_send) raw=inbox_tx;
#endif
#ifdef EIDOLON_HOST_TOOLS
            if(s==&tool.sending) raw=tool.tx;
#endif
            byte=raw[s->at++];
            if(byte==MW_ESCAPE || byte==MW_DELIMITER) {
                s->escape=byte^MW_ESC_XOR;
                byte=MW_ESCAPE;
            }
        } else {
            byte=MW_DELIMITER;
            s->total=0;
            model_out=0;
        }
        x86_out8(MODEL_COM,byte);
    }
}
static void model_pump(void) {
    if(!model_initialized) return;
    const uint64_t now=clk_monotonic_ns(&boot_clock);
    if(model.state==MODEL_READING && now>=model.deadline) model_clear();
    if(model.state==MODEL_WAITING && now>=model.deadline) {
        model.state=MODEL_FAILED;
        model.sending=(model_send){0};
        if(model_out==&model.sending) model_out=0;
    }
#ifdef EIDOLON_HOST_TOOLS
    tool_tick(now);
#endif
    model_transmit();
    for(unsigned i=0;i<MODEL_RX_STEP;i++) {
        const unsigned status=x86_in8(MODEL_COM+MODEL_LSR);
        if(status==0xff || !(status&1)) break;
        const uint8_t byte=x86_in8(MODEL_COM);
        if(status&0x1e) { model.reader.invalid=1; continue; }
        mw_frame frame;
        if(!mw_read(&model.reader,byte,&frame)) continue;
#ifdef EIDOLON_CONVERSATION
        if(frame.kind>=MW_INBOX_LIST && frame.kind<=MW_INBOX_APPEND) {
            if(!inbox_send.total) {
                const unsigned n=inbox_service(&frame,inbox_tx+MW_HEADER);
                (void)model_prepare_send(&inbox_send,inbox_tx,frame.kind,frame.request,n);
            }
            continue;
        }
#endif
#ifdef EIDOLON_HOST_TOOLS
        if(frame.kind==MW_TOOL_RESULT) { tool_receive(&frame); continue; }
#endif
        if(model.state!=MODEL_WAITING || frame.request!=model.sequence ||
           (frame.kind!=MW_SUCCESS && frame.kind!=MW_REFUSED)) continue;
        if(frame.kind==MW_REFUSED || clk_monotonic_ns(&boot_clock)>=model.deadline) {
            model.state=MODEL_FAILED;
        } else {
            bytes(model.reply,frame.payload,frame.length);
            model.reply_size=frame.length;
            model.state=MODEL_REPLIED;
        }
    }
}

static uint64_t model_collect(gu_sandbox *s) {
    if(s->launch.active && s->launch.deadline_ns) {
        const uint64_t waited=clk_monotonic_ns(&boot_clock)-model.started;
        const uint64_t old=s->launch.deadline_ns;
        s->launch.deadline_ns=waited>UINT64_MAX-old?UINT64_MAX:old+waited;
    }
    const unsigned replied=model.state==MODEL_REPLIED;
    const unsigned size=model.reply_size;
    if(!replied || !size) model_clear();
    else {
        const uint64_t now=clk_monotonic_ns(&boot_clock);
        const uint64_t span=UINT64_C(30000000000);
        model.deadline=now>UINT64_MAX-span?UINT64_MAX:now+span;
        model.state=MODEL_READING;
    }
    return replied?(uint64_t)size+1:0;
}

#ifdef EIDOLON_AP_EXEC
static int model_thread_ready(gu_sandbox *s,gu_thread *t) {
    if(model.owner!=s || model.thread!=t || model.state==MODEL_READING) return 1;
    if(model.state==MODEL_WAITING) return 0;
    t->regs.rax=model_collect(s);
    return 1;
}
#endif

static int model_permitted(const gu_sandbox *s) {
    return s->launch.active?(s->launch.granted&GU_CAP_MODEL)!=0:
                            s==&worker_sandbox && model_shell_wait;
}

static uint64_t model_complete(gu_sandbox *s,gu_thread *t,gu_mail *m) {
    launch_state *l=&s->launch;
    const unsigned n=m->q.n;
    m->q.n=0;
    if(!irq_ready || !n || n>GU_MODEL_PROMPT_MAX || model.sequence==UINT64_MAX) return 0;
    if(model.owner==s && model.thread==t && model.state==MODEL_READING) model_clear();
    if(model.owner) return 0;
    const uint64_t now=clk_monotonic_ns(&boot_clock);
    const unsigned wait=l->active?l->model_wait_seconds:model_shell_wait;
    const uint64_t span=(uint64_t)wait*UINT64_C(1000000000);
    if(!wait || (l->deadline_ns && now>=l->deadline_ns) || span>UINT64_MAX-now) return 0;
    int reusable=!l->active;
#ifdef EIDOLON_AP_EXEC
    reusable|=l->resident_ticks!=0;
#endif
    if(reusable) {
        uint64_t *next=l->active?&l->model_next:&model_shell_next;
        if(now<*next || now>UINT64_MAX-UINT64_C(100000000)) return 0;
        *next=now+UINT64_C(100000000);
    } else {
        if(l->model_requests>=MODEL_REQUESTS) return 0;
        ++l->model_requests;
    }
    model_init();
    model.owner=s;
    model.thread=t;
    model.started=now;
    model.deadline=now+span;
    model.state=MODEL_WAITING;
    bytes(model.tx+MW_HEADER,m->q.bytes,n);
    (void)model_prepare_send(&model.sending,model.tx,MW_REQUEST,++model.sequence,n);
#ifdef EIDOLON_AP_EXEC
    if(l->detached) { model_pump(); return 0; }
#endif
    while(model.state==MODEL_WAITING) {
        model_pump();
        if(model.state==MODEL_WAITING) timed_sleep_for(1000000,66667);
    }
    return model_collect(s);
}

static uint64_t model_read(gu_sandbox *s,gu_thread *t,gu_mail *m,uint64_t offset,uint64_t count) {
    m->q.n=0;
    if(model.owner!=s || model.thread!=t || model.state!=MODEL_READING) return 0;
    if(!count) { model_clear(); return 1; }
    if(offset!=model.reply_at || count>EI_DATA || count>model.reply_size-model.reply_at) return 0;
    bytes(m->q.bytes,model.reply+model.reply_at,(unsigned)count);
    model.reply_at+=(unsigned)count;
    m->q.n=(unsigned)count;
    if(model.reply_at==model.reply_size) model_clear();
    return 1;
}
