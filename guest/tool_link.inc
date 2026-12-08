enum { TOOL_BUILDING=1, TOOL_WAITING, TOOL_READING };

static struct {
    gu_sandbox *owner;
    gu_thread *thread;
    uint64_t sequence, deadline;
    unsigned state, size, status, reply_size;
    model_send sending;
    uint8_t tx[MW_HEADER+GU_TOOL_REQUEST_MAX+MW_CHECK];
    uint8_t reply[GU_TOOL_LOG_MAX];
} tool;

static void tool_clear(void) {
    tool.owner=0;
    tool.thread=0;
    tool.state=0;
    tool.size=0;
    tool.reply_size=0;
}

static void tool_stop_send(void) {
    if(model_out==&tool.sending) model_out=0;
    (void)model_prepare_send(&tool.sending,tool.tx,MW_TOOL_CANCEL,tool.sequence,0);
}

static void tool_cancel(const gu_sandbox *s) {
    if(tool.owner!=s) return;
    if(tool.state==TOOL_WAITING) tool_stop_send();
    tool_clear();
}

static void tool_finish(unsigned status,uint64_t now) {
    tool.status=status;
    tool.deadline=now+UINT64_C(30000000000);
    tool.state=TOOL_READING;
}

static void tool_tick(uint64_t now) {
    if(!tool.state || now<tool.deadline) return;
    if(tool.state==TOOL_WAITING) {
        tool_stop_send();
        tool_finish(GU_TOOL_TIMEOUT,now);
    } else tool_clear();
}

static void tool_receive(const mw_frame *frame) {
    if(tool.state!=TOOL_WAITING || frame->request!=tool.sequence ||
       !frame->length || frame->length>1+GU_TOOL_LOG_MAX) return;
    const unsigned status=frame->payload[0];
    if(status<GU_TOOL_OK || status>GU_TOOL_UNAVAILABLE) return;
    const uint64_t now=clk_monotonic_ns(&boot_clock);
    tool_tick(now);
    if(tool.state!=TOOL_WAITING) return;
    tool.reply_size=frame->length-1;
    bytes(tool.reply,frame->payload+1,tool.reply_size);
    tool_finish(status,now);
}

static uint64_t tool_submit(gu_sandbox *s,gu_thread *t,gu_mail *m,uint64_t op) {
    const unsigned n=m->q.n;
    m->q.n=0;
    if(!irq_ready || !s->launch.tool_kind) return 0;
    const uint64_t now=clk_monotonic_ns(&boot_clock);
    tool_tick(now);
    if(op==GU_TOOL_BEGIN) {
        if(tool.owner || tool.sending.total || tool.sequence==UINT64_MAX || n<GU_TOOL_HEADER ||
           n>EI_DATA || m->q.bytes[0]!=s->launch.tool_kind) return 0;
        const unsigned name=m->q.bytes[1];
        const uint64_t seconds=mw_get(m->q.bytes+2,4);
        if(!name || name>GU_TOOL_NAME_MAX || n!=GU_TOOL_HEADER+name ||
           !seconds || seconds>GU_TOOL_MAX_SECONDS) return 0;
        model_init();
        if(!tool.sequence) tool.sequence=model_sequence_base();
        tool.owner=s;
        tool.thread=t;
        tool.state=TOOL_BUILDING;
        tool.deadline=now+UINT64_C(30000000000);
        tool.size=n;
        bytes(tool.tx+MW_HEADER,m->q.bytes,n);
        return ++tool.sequence;
    }
    if(tool.owner!=s || tool.thread!=t || tool.state!=TOOL_BUILDING) return 0;
    if(op==GU_TOOL_APPEND) {
        const unsigned header=GU_TOOL_HEADER+tool.tx[MW_HEADER+1];
        if(!n || n>EI_DATA || n>GU_TOOL_PATCH_MAX-(tool.size-header)) return 0;
        bytes(tool.tx+MW_HEADER+tool.size,m->q.bytes,n);
        tool.size+=n;
        return tool.sequence;
    }
    if(op!=GU_TOOL_SEND || n) return 0;
    tool.deadline=now+mw_get(tool.tx+MW_HEADER+2,4)*UINT64_C(1000000000);
    tool.state=TOOL_WAITING;
    (void)model_prepare_send(&tool.sending,tool.tx,MW_TOOL_REQUEST,tool.sequence,tool.size);
    return tool.sequence;
}

static uint64_t tool_read(gu_sandbox *s,gu_thread *t,gu_mail *m,uint64_t id,
                          uint64_t offset,uint64_t n) {
    m->q.n=0;
    const uint64_t now=clk_monotonic_ns(&boot_clock);
    tool_tick(now);
    if(tool.owner!=s || tool.thread!=t || id!=tool.sequence) return GU_TOOL_DENIED;
    if(!n && offset==UINT64_MAX) {
        tool_cancel(s);
        return GU_TOOL_OK;
    }
    if(tool.state!=TOOL_READING) {
        t->tool_poll_until=now+UINT64_C(10000000);
        return GU_TOOL_PENDING;
    }
    if(n>EI_DATA || offset>tool.reply_size) return GU_TOOL_BAD_REQUEST;
    if(n>tool.reply_size-offset) n=tool.reply_size-offset;
    bytes(m->q.bytes,tool.reply+(size_t)offset,(unsigned)n);
    m->q.n=(unsigned)n;
    return tool.status;
}
