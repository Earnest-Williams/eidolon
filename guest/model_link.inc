enum { MODEL_COM=0x2f8, MODEL_REQUESTS=4, MODEL_LSR=5, MODEL_FIFO=16 };
enum { MODEL_UNINITIALIZED, MODEL_READY, MODEL_UNSAFE };
static unsigned model_link_state;

_Static_assert(GU_MODEL_PROMPT_MAX<=EI_DATA && GU_MODEL_REPLY_MAX<=EI_DATA,
               "model message fits the mailbox");

static int model_uart_ready(unsigned mask,uint64_t until) {
    for(;;) {
        if(clk_monotonic_ns(&boot_clock)>=until) return 0;
        const unsigned status=x86_in8(MODEL_COM+MODEL_LSR);
        if(status==0xff || (status&0x1e)) return 0;
        if(status&mask) return 1;
        timed_sleep_for(1000000,66667);
    }
}

static int model_send(const unsigned char *p,unsigned n,uint64_t until) {
    for(unsigned i=0;i<n;) {
        if(!model_uart_ready(0x20,until)) return 0;
        const unsigned end=n-i>MODEL_FIFO?i+MODEL_FIFO:n;
        do x86_out8(MODEL_COM,p[i++]); while(i<end);
    }
    return 1;
}

static int model_receive(unsigned char *p,unsigned n,uint64_t until) {
    for(unsigned i=0;i<n;i++) {
        if(!model_uart_ready(1,until)) return 0;
        p[i]=x86_in8(MODEL_COM);
    }
    return 1;
}

static int model_exchange(gu_mail *m,unsigned n,uint64_t until) {
    if(model_link_state==MODEL_UNINITIALIZED) {
        x86_out8(MODEL_COM+3,0x03);
        x86_out8(MODEL_COM+1,0x00);
        x86_out8(MODEL_COM+3,0x83);
        x86_out8(MODEL_COM,0x01);
        x86_out8(MODEL_COM+1,0x00);
        x86_out8(MODEL_COM+3,0x03);
        x86_out8(MODEL_COM+2,0xc7);
        x86_out8(MODEL_COM+4,0x03);
        model_link_state=MODEL_UNSAFE;
        const unsigned char greeting[]={'E','I','M','H'};
        unsigned char ack[4];
        if(!model_send(greeting,sizeof(greeting),until) ||
           !model_receive(ack,sizeof(ack),until) ||
           ack[0]!='E' || ack[1]!='I' || ack[2]!='M' || ack[3]!='A') return 0;
    }
    model_link_state=MODEL_UNSAFE;
    const unsigned char request[]={'E','I','M','Q',n&255,n>>8};
    unsigned char reply[7];
    if(!model_send(request,sizeof(request),until) ||
       !model_send(m->q.bytes,n,until) || !model_receive(reply,sizeof(reply),until)) return 0;
    const unsigned status=reply[4], got=reply[5]|(unsigned)reply[6]<<8;
    if(reply[0]!='E' || reply[1]!='I' || reply[2]!='M' || reply[3]!='R' ||
       status>1 || (status && got) || got>GU_MODEL_REPLY_MAX ||
       !model_receive(m->q.bytes,got,until)) return 0;
    model_link_state=MODEL_READY;
    m->q.n=got;
    return !status;
}
/* The program is not running while the model answers, so the wait has
   its own limit and does not count against the launch's time. */
static int model_complete(launch_state *l,gu_mail *m) {
    const unsigned n=m->q.n;
    m->q.n=0;
    if(!irq_ready || !n || n>GU_MODEL_PROMPT_MAX || !l->model_wait_seconds ||
       l->model_requests==MODEL_REQUESTS || model_link_state==MODEL_UNSAFE) return 0;
    const uint64_t now=clk_monotonic_ns(&boot_clock);
    const uint64_t span=(uint64_t)l->model_wait_seconds*UINT64_C(1000000000);
    if(now>=l->deadline_ns || span>UINT64_MAX-now) return 0;
    ++l->model_requests;
    const int answered=model_exchange(m,n,now+span);
    const uint64_t waited=clk_monotonic_ns(&boot_clock)-now;
    l->deadline_ns=waited>UINT64_MAX-l->deadline_ns?UINT64_MAX:l->deadline_ns+waited;
    return answered;
}
