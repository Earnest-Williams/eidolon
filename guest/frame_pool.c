#include "frame_pool.h"
#include "byte_ops.h"

static void zero(uint8_t *p) { gu_zero_bytes(p,FP_BYTES); }
static uint8_t *local(const void *context,unsigned i) {
    return (uint8_t *)context+(size_t)i*FP_BYTES;
}
static uint64_t *word(const fp_pool *p,unsigned level,unsigned w) {
    return &p->runs[p->level_at[level]+w].bits;
}
static void mark(fp_pool *p,unsigned i) {
    for(unsigned level=0;level<p->levels;level++,i>>=6) {
        uint64_t *w=word(p,level,i>>6);
        const uint64_t was=*w;
        *w=was|UINT64_C(1)<<(i&63);
        if(was) return;
    }
}
static void unmark(fp_pool *p,unsigned i) {
    for(unsigned level=0;level<p->levels;level++,i>>=6) {
        uint64_t *w=word(p,level,i>>6);
        *w&=~(UINT64_C(1)<<(i&63));
        if(*w) return;
    }
}
static int marked(const fp_pool *p,unsigned i) {
    return (*word(p,0,i>>6)>>(i&63))&1;
}
/* The last marked position at or below i on this level. Frame 0 always
   starts a run, so one exists on every level. */
static unsigned marked_below(const fp_pool *p,unsigned level,unsigned i) {
    unsigned w=i>>6;
    uint64_t v=*word(p,level,w)&(~UINT64_C(0)>>(63-(i&63)));
    if(!v) {
        if(level+1<p->levels) w=marked_below(p,level+1,w-1);
        else do --w; while(!*word(p,level,w));
        v=*word(p,level,w);
    }
    return w*64+63-(unsigned)__builtin_clzll(v);
}
static void start(fp_pool *p,unsigned i,unsigned count,fp_record record) {
    fp_run *r=&p->runs[i];
    r->first=i; r->count=count; r->record=record;
    mark(p,i);
    ++p->used;
}
int fp_init_spans(fp_pool *p,fp_run *runs,unsigned frames,unsigned slots,
                  fp_resolve resolve,const void *context,unsigned reserve,uint64_t recovery) {
    if(!p || !runs || !resolve || !frames || frames>FP_FRAMES_MAX || slots<frames ||
       reserve>=frames || !!reserve!=!!recovery) return 0;
    p->sequence=p->dma_sequence=p->loan_sequence=0;
    p->budget_count=p->closed=0;
    p->incarnation_sequence=0;
    gu_zero_bytes(p->budgets,sizeof(p->budgets));
    p->runs=runs; p->frames=frames; p->reserve=reserve; p->recovery=recovery;
    p->resolve=resolve; p->context=context;
    p->used=p->levels=0;
    unsigned words=frames, at=0;
    do {
        words=(words+63)/64;
        p->level_at[p->levels++]=at;
        for(unsigned k=0;k<words;k++) runs[at+k].bits=0;
        at+=words;
    } while(words>1 && p->levels<FP_LEVELS);
    uintptr_t previous=0;
    unsigned open=0;
    for(unsigned i=0;i<frames;i++) {
        uintptr_t address=(uintptr_t)resolve(context,i);
        if(!i || i==frames-reserve || address-previous!=FP_BYTES)
            start(p,open=i,1,(fp_record){.state=FP_FRESH});
        else ++runs[open].count;
        previous=address;
    }
    return 1;
}
void fp_init(fp_pool *p,uint8_t backing[FP_FRAMES][FP_BYTES]) {
    (void)fp_init_spans(p,p->small,FP_FRAMES,FP_FRAMES,local,backing,0,0);
    for(unsigned i=0;i<FP_FRAMES;i++) zero(backing[i]);
    p->runs[0].record.state=FP_ZERO;
}
uint8_t *fp_physical(const fp_pool *p,unsigned i) {
    return i<p->frames?p->resolve(p->context,i):0;
}
/* A run is named by its first frame; the run after it starts at
   first+count, and the pool ends at frames. */
static unsigned locate(const fp_pool *p,unsigned i) { return marked_below(p,0,i); }
/* Make frame i, in the run at r or just past it, start a run. */
static unsigned split(fp_pool *p,unsigned r,unsigned i) {
    fp_run *head=&p->runs[r];
    if(i==r || i==r+head->count) return i;
    fp_record record=head->record;
    const unsigned offset=i-r;
    if(record.owner) record.serial+=offset;
    start(p,i,head->count-offset,record);
    head->count=offset;
    return i;
}
static int join(fp_pool *p,unsigned a) {
    const unsigned b=a+p->runs[a].count;
    if(b>=p->frames) return 0;
    fp_run *x=&p->runs[a], *y=&p->runs[b];
    fp_record *u=&x->record,*v=&y->record;
    /* Mapped runs join too, so a program's memory stays a few runs. */
    if(y->first==p->frames-p->reserve || u->state!=v->state || u->owner!=v->owner ||
       u->mapped!=v->mapped || u->loan_mapped || v->loan_mapped ||
       u->dma || v->dma || u->loan || v->loan || u->borrower || v->borrower ||
       (u->owner && u->serial+x->count!=v->serial) ||
       (uintptr_t)fp_physical(p,y->first)-(uintptr_t)fp_physical(p,y->first-1)!=FP_BYTES) return 0;
    x->count+=y->count;
    unmark(p,b);
    --p->used;
    return 1;
}
static void compact(fp_pool *p,unsigned i) {
    unsigned r=locate(p,i);
    if(r) {
        const unsigned before=locate(p,r-1);
        if(join(p,before)) r=before;
    }
    (void)join(p,r);
}
static const fp_run *lookup(const fp_pool *p,fp_lease l) {
    if(l.index>=p->frames || !l.owner || !l.serial) return 0;
    const fp_run *r=&p->runs[locate(p,l.index)];
    return r->record.owner==l.owner &&
           r->record.serial+(l.index-r->first)==l.serial?r:0;
}
int fp_info(const fp_pool *p,fp_lease l,fp_record *out) {
    const fp_run *r=lookup(p,l);
    if(!r || !out) return 0;
    *out=r->record; out->serial=l.serial;
    return 1;
}
int fp_lease_at(const fp_pool *p,unsigned i,uint64_t owner,fp_lease *out) {
    if(!p || !out || !owner || i>=p->frames) return 0;
    const fp_run *r=&p->runs[locate(p,i)];
    if(r->record.owner!=owner || r->record.state!=FP_OWNED) return 0;
    *out=(fp_lease){i,owner,r->record.serial+(i-r->first)};
    return 1;
}
static fp_record *isolate(fp_pool *p,unsigned i) {
    unsigned k=split(p,locate(p,i),i);
    split(p,k,i+1);
    return &p->runs[k].record;
}
static unsigned find_budget(const fp_budget *b,unsigned n,uint64_t owner) {
    for(unsigned i=0;i<n;i++) if(b[i].owner==owner) return i;
    return FP_ACCOUNTS;
}
#define FP_INCAR_FIRST (UINT64_C(1)<<62)
#define FP_INCAR_END (UINT64_C(1)<<63)
static int incarnation_id(uint64_t id) { return id>=FP_INCAR_FIRST && id<FP_INCAR_END; }
int fp_configure(fp_pool *p,const fp_budget *b,unsigned n) {
    if(p->sequence || p->budget_count || !n || n>FP_ACCOUNTS) return 0;
    unsigned root=0,delegated[FP_ACCOUNTS]={0};
    for(unsigned i=0;i<n;i++) {
        if(!b[i].owner || incarnation_id(b[i].owner) || b[i].owner==p->recovery || !b[i].limit || b[i].limit>p->frames-p->reserve ||
           b[i].reserve>b[i].limit || find_budget(b,i,b[i].owner)!=FP_ACCOUNTS) return 0;
        if(!b[i].parent) {
            root+=b[i].reserve;
            if(root>p->frames-p->reserve) return 0;
        } else {
            /* Parent-before-child ordering gives a bounded acyclic forest. */
            unsigned j=find_budget(b,i,b[i].parent);
            if(j==FP_ACCOUNTS || b[i].limit>b[j].limit) return 0;
            delegated[j]+=b[i].reserve;
            if(delegated[j]>b[j].reserve) return 0;
        }
    }
    for(unsigned i=0;i<n;i++) p->budgets[i]=b[i];
    p->budget_count=n;
    return 1;
}
static unsigned account(const fp_pool *p,uint64_t owner) {
    return find_budget(p->budgets,p->budget_count,owner);
}
static int closed(const fp_pool *p,unsigned i) { return (p->closed&(1u<<i))!=0; }

static void snapshot(const fp_pool *p,fp_usage *usage) {
    const unsigned n=p->budget_count;
    for(unsigned i=0;i<n;i++) usage[i]=(fp_usage){.limit=p->budgets[i].limit};
    for(unsigned f=0;f<p->frames;f+=p->runs[f].count) {
        const fp_record *r=&p->runs[f].record;
        unsigned count=p->runs[f].count;
        unsigned i=account(p,r->owner);
        if(i==FP_ACCOUNTS) continue;
        if(r->state==FP_OWNED) usage[i].owned+=count;
        if(r->state==FP_DIRTY) usage[i].dirty+=count;
        if(r->state==FP_QUARANTINE) usage[i].quarantined+=count;
    }
    for(unsigned i=n;i--;) {
        fp_usage *u=&usage[i];
        u->subtree_used+=u->owned+u->dirty+u->quarantined;
        unsigned j=account(p,p->budgets[i].parent);
        if(!closed(p,i) || (j!=FP_ACCOUNTS && u->subtree_used))
            u->reserve=p->budgets[i].reserve-u->delegated;
        if(j!=FP_ACCOUNTS) {
            usage[j].subtree_used+=u->subtree_used;
            if(!closed(p,i) || u->subtree_used) usage[j].delegated+=p->budgets[i].reserve;
        }
    }
}
int fp_usage_read(const fp_pool *p,uint64_t owner,fp_usage *out) {
    unsigned slot=account(p,owner);
    if(slot==FP_ACCOUNTS) return 0;
    fp_usage usage[FP_ACCOUNTS];
    snapshot(p,usage);
    *out=usage[slot];
    return 1;
}
int fp_close_budget(fp_pool *p,uint64_t owner) {
    unsigned slot=account(p,owner);
    if(slot==FP_ACCOUNTS || closed(p,slot)) return 0;
    fp_usage usage[FP_ACCOUNTS];
    snapshot(p,usage);
    if(usage[slot].owned) return 0;
    for(unsigned i=0;i<p->frames;i+=p->runs[i].count)
        if(p->runs[i].record.borrower==owner) return 0;
    /* A parent closes only after every child is closed and drained,
       even when its delegation happens to be zero frames. */
    for(unsigned i=slot+1;i<p->budget_count;i++)
        if(p->budgets[i].parent==owner && (!closed(p,i) || usage[i].subtree_used)) return 0;
    p->closed|=1u<<slot;
    return 1;
}
static int vacant(enum fp_state s) { return s==FP_FRESH || s==FP_ZERO; }
int fp_renew_root(fp_pool *p,uint64_t old_owner,uint64_t new_owner) {
    unsigned i=account(p,old_owner);
    if(i==FP_ACCOUNTS || !closed(p,i) || p->budgets[i].parent ||
       new_owner<=old_owner || incarnation_id(new_owner) || new_owner==p->recovery ||
       account(p,new_owner)!=FP_ACCOUNTS) return 0;
    for(unsigned j=0;j<p->budget_count;j++)
        if(p->budgets[j].parent==old_owner) return 0;
    fp_usage usage[FP_ACCOUNTS];
    snapshot(p,usage);
    if(usage[i].subtree_used) return 0;
    /* Closing a root lends its idle capacity to existing consumers.
       Reopening is a new backed promise, not a transfer of those frames. */
    unsigned held=p->budgets[i].reserve, free=0;
    for(unsigned j=0;j<p->budget_count;j++) {
        const fp_usage *u=&usage[j];
        unsigned own=u->owned+u->dirty+u->quarantined;
        if(own<u->reserve) held+=u->reserve-own;
    }
    for(unsigned j=0;j<p->frames;j+=p->runs[j].count)
        if(p->runs[j].first<p->frames-p->reserve && vacant(p->runs[j].record.state))
            free+=p->runs[j].count;
    if(held>free) return 0;
    /* A closed standalone root has no outstanding inbound loan. */
    p->budgets[i].owner=new_owner;
    p->closed&=~(1u<<i);
    return 1;
}
static int can_take(const fp_pool *p,uint64_t owner,unsigned n) {
    if(!owner || !n || n>p->frames || n>UINT64_MAX-p->sequence) return 0;
    unsigned boundary=p->frames-p->reserve;
    unsigned low=owner==p->recovery?boundary:0, high=owner==p->recovery?p->frames:boundary;
    unsigned free=0,held=0;
    for(unsigned i=0;i<p->frames;i+=p->runs[i].count)
        if(vacant(p->runs[i].record.state) && p->runs[i].first>=low && p->runs[i].first<high)
            free+=p->runs[i].count;
    if(p->budget_count && owner!=p->recovery) {
        unsigned requester=account(p,owner);
        if(requester==FP_ACCOUNTS || closed(p,requester)) return 0;
        fp_usage usage[FP_ACCOUNTS];
        unsigned subtree_held[FP_ACCOUNTS]={0};
        snapshot(p,usage);
        for(unsigned i=p->budget_count;i--;) {
            const fp_usage *u=&usage[i];
            unsigned used=u->owned+u->dirty+u->quarantined;
            if(i!=requester && used<u->reserve) {
                unsigned missing=u->reserve-used;
                subtree_held[i]+=missing;
                held+=missing;
            }
            unsigned j=account(p,p->budgets[i].parent);
            if(j!=FP_ACCOUNTS) subtree_held[j]+=subtree_held[i];
        }
        for(unsigned i=requester;i!=FP_ACCOUNTS;i=account(p,p->budgets[i].parent))
            if(usage[i].subtree_used+n+subtree_held[i]>usage[i].limit) return 0;
    }
    return held<=free && n<=free-held;
}
int fp_take_many(fp_pool *p,uint64_t owner,unsigned n,fp_lease *out) {
    if(!out || !can_take(p,owner,n)) return 0;
    unsigned boundary=p->frames-p->reserve;
    unsigned low=owner==p->recovery?boundary:0, high=owner==p->recovery?p->frames:boundary;
    for(unsigned k=0,j=0;k<p->frames && j<n;k+=p->runs[k].count) {
        const fp_run *r=&p->runs[k];
        unsigned first=r->first;
        if(!vacant(r->record.state) || first<low || first>=high) continue;
        int fresh=r->record.state==FP_FRESH;
        unsigned take=r->count<n-j?r->count:n-j;
        split(p,k,first+take);
        p->runs[k].record=(fp_record){.owner=owner,.serial=p->sequence+1,.state=FP_OWNED};
        for(unsigned i=first;i<first+take;i++) {
            if(fresh) zero(fp_physical(p,i));
            out[j++]=(fp_lease){i,owner,++p->sequence};
        }
    }
    return 1;
}
int fp_open_incarnation(fp_pool *p,uint64_t parent,unsigned limit,unsigned reserve,
                        unsigned fixed,uint64_t *owner,fp_lease *out) {
    unsigned j=account(p,parent),i=p->budget_count;
    if(j==FP_ACCOUNTS || closed(p,j) || i==FP_ACCOUNTS ||
       !fixed || fixed>limit || reserve>limit || limit>p->budgets[j].limit ||
       !owner || !out || p->incarnation_sequence>=FP_INCAR_END-FP_INCAR_FIRST) return 0;
    fp_usage usage[FP_ACCOUNTS];
    snapshot(p,usage);
    if(reserve>usage[j].reserve) return 0;
    uint64_t id=FP_INCAR_FIRST+p->incarnation_sequence;
    if(id==p->recovery && ++id==FP_INCAR_END) return 0;
    fp_budget saved=p->budgets[i];
    p->budgets[i]=(fp_budget){id,limit,reserve,parent};
    p->budget_count=i+1;
    /* Check the entire reservation before granting the fixed subset. No
       observer can see the tentative budget in this synchronous allocator. */
    if((reserve>fixed && !can_take(p,id,reserve)) || !fp_take_many(p,id,fixed,out)) {
        p->budget_count=i;
        p->budgets[i]=saved;
        return 0;
    }
    p->incarnation_sequence=id-FP_INCAR_FIRST+1;
    *owner=id;
    return 1;
}
int fp_drop_incarnation(fp_pool *p,uint64_t owner) {
    unsigned i=account(p,owner);
    if(!incarnation_id(owner) || i==FP_ACCOUNTS || !closed(p,i)) return 0;
    fp_usage usage[FP_ACCOUNTS];
    snapshot(p,usage);
    if(usage[i].subtree_used) return 0;
    for(unsigned j=i+1;j<p->budget_count;j++) if(p->budgets[j].parent==owner) return 0;
    for(unsigned j=i+1;j<p->budget_count;j++) p->budgets[j-1]=p->budgets[j];
    p->budgets[--p->budget_count]=(fp_budget){0};
    unsigned low=(1u<<i)-1;
    p->closed=(p->closed&low)|((p->closed>>1)&~low);
    return 1;
}
int fp_take(fp_pool *p,uint64_t owner,fp_lease *out) {
    return fp_take_many(p,owner,1,out);
}
uint8_t *fp_map(fp_pool *p,fp_lease l) {
    fp_record r;
    if(!fp_info(p,l,&r) || r.state!=FP_OWNED || r.mapped || r.loan) return 0;
    isolate(p,l.index)->mapped=1;
    compact(p,l.index);
    return fp_physical(p,l.index);
}
int fp_unmapped(fp_pool *p,fp_lease l) {
    fp_record r;
    if(!fp_info(p,l,&r) || r.state!=FP_OWNED || !r.mapped) return 0;
    isolate(p,l.index)->mapped=0;
    compact(p,l.index);
    return 1;
}
uint64_t fp_dma_pin(fp_pool *p,fp_lease l) {
    fp_record r;
    if(!fp_info(p,l,&r) || r.state!=FP_OWNED || r.dma || r.loan ||
       p->dma_sequence==UINT64_MAX) return 0;
    return isolate(p,l.index)->dma=++p->dma_sequence;
}
int fp_dma_done(fp_pool *p,fp_lease l,uint64_t token) {
    fp_record r;
    if(!fp_info(p,l,&r) || !token || token!=r.dma ||
       (r.state!=FP_OWNED && r.state!=FP_QUARANTINE)) return 0;
    fp_record *x=isolate(p,l.index);
    x->dma=0;
    if(x->state==FP_QUARANTINE) x->state=FP_DIRTY;
    compact(p,l.index);
    return 1;
}
uint64_t fp_loan_grant(fp_pool *p,fp_lease l,uint64_t borrower) {
    fp_record r;
    if(!fp_info(p,l,&r) || r.state!=FP_OWNED || r.mapped || r.dma || r.loan ||
       !borrower || borrower==l.owner || borrower==p->recovery || l.owner==p->recovery || p->loan_sequence==UINT64_MAX) return 0;
    if(p->budget_count) {
        unsigned i=account(p,borrower);
        if(i==FP_ACCOUNTS || closed(p,i)) return 0;
    }
    fp_record *x=isolate(p,l.index);
    x->borrower=borrower;
    return x->loan=++p->loan_sequence;
}
static int loan_info(fp_pool *p,fp_lease l,uint64_t token,fp_record *r) {
    return fp_info(p,l,r) && r->state==FP_OWNED && token && r->loan==token;
}
const uint8_t *fp_loan_map(fp_pool *p,fp_lease l,uint64_t borrower,uint64_t token) {
    fp_record r;
    if(!loan_info(p,l,token,&r) || r.borrower!=borrower || r.loan_mapped) return 0;
    isolate(p,l.index)->loan_mapped=1;
    return fp_physical(p,l.index);
}
int fp_loan_unmapped(fp_pool *p,fp_lease l,uint64_t borrower,uint64_t token) {
    fp_record r;
    if(!loan_info(p,l,token,&r) || r.borrower!=borrower || !r.loan_mapped) return 0;
    isolate(p,l.index)->loan_mapped=0;
    return 1;
}
int fp_loan_revoke(fp_pool *p,fp_lease l,uint64_t token) {
    fp_record r;
    if(!loan_info(p,l,token,&r) || r.loan_mapped) return 0;
    fp_record *x=isolate(p,l.index);
    x->borrower=x->loan=0;
    compact(p,l.index);
    return 1;
}
int fp_retire(fp_pool *p,fp_lease l) {
    fp_record r;
    if(!fp_info(p,l,&r) || r.state!=FP_OWNED || r.mapped || r.loan) return 0;
    isolate(p,l.index)->state=r.dma?FP_QUARANTINE:FP_DIRTY;
    compact(p,l.index);
    return 1;
}
static void scrub_span(fp_pool *p,unsigned r,unsigned first,unsigned n) {
    r=split(p,r,first);
    split(p,r,first+n);
    for(unsigned i=first;i<first+n;i++) zero(fp_physical(p,i));
    p->runs[r].record=(fp_record){0};
    compact(p,first);
}
int fp_scrub_many(fp_pool *p,uint64_t owner,const fp_lease *leases,unsigned n) {
    if(!owner || !leases || !n || n>p->frames) return 0;
    for(unsigned i=0;i<n;i++) {
        fp_lease l=leases[i];
        fp_record state;
        if(l.owner!=owner || (i && l.index<=leases[i-1].index) ||
           !fp_info(p,l,&state) || state.state!=FP_DIRTY ||
           state.mapped || state.dma || state.loan || state.loan_mapped) return 0;
    }
    for(unsigned i=0;i<n;) {
        unsigned first=leases[i].index, r=locate(p,first);
        unsigned end=p->runs[r].first+p->runs[r].count, count=1;
        while(i+count<n && first+count<end && leases[i+count].index==first+count)
            ++count;
        scrub_span(p,r,first,count);
        i+=count;
    }
    return 1;
}
int fp_scrub_lease(fp_pool *p,fp_lease l) {
    return fp_scrub_many(p,l.owner,&l,1);
}
unsigned fp_scrub(fp_pool *p,unsigned budget) {
    unsigned n=0, next=0;
    while(next<p->frames && n<budget) {
        unsigned j=locate(p,next);
        fp_run r=p->runs[j];
        if(r.record.state!=FP_DIRTY) { next=r.first+r.count; continue; }
        unsigned take=r.count<budget-n?r.count:budget-n;
        scrub_span(p,j,r.first,take);
        next=r.first+take;
        n+=take;
    }
    return n;
}

static unsigned owner_frames(const fp_owner_row *row) {
    return row->owned+row->quarantined+row->dirty;
}
static int charged(const fp_record *r) {
    return r->state==FP_OWNED || r->state==FP_QUARANTINE || r->state==FP_DIRTY;
}

int fp_summarize(const fp_pool *p,fp_summary *sum,fp_owner_row *rows,unsigned max) {
    fp_summary s={0};
    if(!p || !sum || (max && !rows) || !p->runs ||
       p->frames>FP_FRAMES_MAX || p->used>p->frames || !p->used ||
       !p->levels || p->levels>FP_LEVELS || p->level_at[0]) return 0;
    unsigned next=0, shown=0, seen=0;
    while(next<p->frames) {
        const fp_run *r=&p->runs[next];
        if(!marked(p,next) || r->first!=next || !r->count || r->count>p->frames-next ||
           ++seen>p->used) return 0;
        next+=r->count;
        const fp_record *x=&r->record;
        switch(x->state) {
        case FP_FRESH: s.fresh+=r->count; continue;
        case FP_ZERO: s.zero+=r->count; continue;
        case FP_OWNED: s.owned+=r->count; break;
        case FP_QUARANTINE: s.quarantined+=r->count; break;
        case FP_DIRTY: s.dirty+=r->count; break;
        default: return 0;
        }
        if(x->dma) s.dma+=r->count;
        if(x->borrower) s.loaned+=r->count;
    }
    if(seen!=p->used) return 0;
    /* Aggregate all runs of each owner before deciding whether it belongs
       in the largest max holders. No allocation, and all scans are
       bounded by the validated run count. Equal totals keep run order. */
    for(unsigned i=0;i<p->frames;i+=p->runs[i].count) {
        const fp_record *x=&p->runs[i].record;
        if(!charged(x)) continue;
        unsigned earlier=0;
        while(earlier<i) {
            const fp_record *r=&p->runs[earlier].record;
            if(r->owner==x->owner && charged(r)) break;
            earlier+=p->runs[earlier].count;
        }
        if(earlier<i) continue;
        ++s.owners;
        if(!max) continue;
        fp_owner_row row={.owner=x->owner};
        for(unsigned j=i;j<p->frames;j+=p->runs[j].count) {
            const fp_run *r=&p->runs[j];
            const fp_record *q=&r->record;
            if(q->owner!=row.owner || !charged(q)) continue;
            if(q->state==FP_OWNED) row.owned+=r->count;
            else if(q->state==FP_QUARANTINE) row.quarantined+=r->count;
            else row.dirty+=r->count;
            if(q->dma) row.dma+=r->count;
            if(q->borrower) row.loaned+=r->count;
        }
        unsigned at=0;
        while(at<shown && owner_frames(&rows[at])>=owner_frames(&row)) ++at;
        if(at==max) continue;
        if(shown<max) ++shown;
        for(unsigned j=shown-1;j>at;j--) rows[j]=rows[j-1];
        rows[at]=row;
    }
    s.frames=p->frames; s.runs=p->used; s.more=s.owners-shown;
    *sum=s;
    return 1;
}
