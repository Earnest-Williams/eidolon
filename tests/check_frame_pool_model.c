/* Model-based random test of the frame pool.

   Every operation is applied to the pool and to a per-frame model, and
   after each step the pool's runs must describe exactly the model. N
   chooses the pool size and so how many levels the index of run starts
   has: 96 frames use two, 9,000 use three. Frame 40 is not physically
   next to frame 39, and the last RES frames are the recovery reserve;
   no run may cross either. Arguments: iterations, seed. */
#include "../guest/frame_pool.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef N
#define N 96
#endif
enum { RES=4 };
#define RECOV 999
static uint8_t backing[N+1][FP_BYTES];
/* two discontiguous spans to exercise the physical-adjacency rule */
static uint8_t *resolve(const void *c,unsigned i){ (void)c; return i<40?backing[i]:backing[i+1]; }
typedef struct { int state; uint64_t owner,serial,dma,loan,borrower; int mapped,lmapped; } M;
static M m[N];
static fp_run runs[N];
static fp_pool p;
static uint64_t rnd_state=1;
static unsigned rnd(unsigned n){ rnd_state=rnd_state*6364136223846793005ULL+1442695040888963407ULL; return (unsigned)(rnd_state>>33)%n; }
static void check(void){
    unsigned next=0, seen=0;
    assert(p.used>=1 && p.used<=N);
    while(next<N){
        const fp_run *run=&p.runs[next];
        assert(run->first==next && run->count && run->count<=N-next);
        for(unsigned k=0;k<run->count;k++){
            unsigned i=next+k; const fp_record *x=&run->record;
            assert((int)x->state==m[i].state);
            assert(x->owner==m[i].owner);
            if(x->owner) assert(x->serial+k==m[i].serial);
            assert(!!x->mapped==m[i].mapped && !!x->loan_mapped==m[i].lmapped);
            assert(x->dma==m[i].dma && x->loan==m[i].loan && x->borrower==m[i].borrower);
            if(k) assert(i!=N-RES && i!=40);
        }
        next+=run->count; ++seen;
    }
    assert(next==N && seen==p.used);
    fp_summary s; assert(fp_summarize(&p,&s,0,0));
    for(unsigned i=0;i<N;i++) if(m[i].state==FP_ZERO){ for(unsigned b=0;b<FP_BYTES;b+=511) assert(!fp_physical(&p,i)[b]); }
}
int main(int argc,char **argv){
    unsigned long iters=argc>1?strtoul(argv[1],0,0):200000; const uint64_t seed=argc>2?strtoull(argv[2],0,0):1; rnd_state=seed;
    memset(backing,0xaa,sizeof backing);
    assert(fp_init_spans(&p,runs,N,N,resolve,0,RES,RECOV));
    for(unsigned i=0;i<N;i++) m[i].state=FP_FRESH;
    fp_budget b[]={{1,N*60/96,N*20/96,0},{2,N*40/96,N*10/96,0},{3,N*30/96,N*10/96,1}};
    assert(fp_configure(&p,b,3));
    fp_lease held[N]; unsigned nheld=0;
    for(unsigned long it=0;it<iters;it++){
        unsigned op=rnd(12);
        if(op<3){
            uint64_t owner=(uint64_t[]){1,2,3,RECOV}[rnd(4)]; unsigned n=1+rnd(N>96?200:9); fp_lease out[256];
            uint64_t seq=p.sequence;
            if(fp_take_many(&p,owner,n,out)){
                for(unsigned k=0;k<n;k++){
                    unsigned i=out[k].index; assert(i<N && (m[i].state==FP_FRESH||m[i].state==FP_ZERO));
                    assert((owner==RECOV)==(i>=N-RES));
                    for(unsigned bb=0;bb<FP_BYTES;bb+=97) assert(!fp_physical(&p,i)[bb]);
                    m[i]=(M){FP_OWNED,owner,out[k].serial,0,0,0,0,0}; assert(out[k].serial==seq+k+1);
                    held[nheld++]=out[k];
                }
            } else assert(p.sequence==seq);
        } else if(nheld){
            unsigned h=rnd(nheld); fp_lease l=held[h]; unsigned i=l.index; M *x=&m[i];
            switch(op){
            case 3: { uint8_t *q=fp_map(&p,l); int ok=x->state==FP_OWNED&&!x->mapped&&!x->loan; assert(!!q==ok); if(q){x->mapped=1; q[rnd(FP_BYTES)]=0x55;} } break;
            case 4: { int r=fp_unmapped(&p,l); int ok=x->state==FP_OWNED&&x->mapped; assert(r==ok); if(r)x->mapped=0; } break;
            case 5: { uint64_t t=fp_dma_pin(&p,l); int ok=x->state==FP_OWNED&&!x->dma&&!x->loan; assert(!!t==ok); if(t)x->dma=t; } break;
            case 6: { uint64_t t=x->dma; int r=fp_dma_done(&p,l,t); int ok=t&&(x->state==FP_OWNED||x->state==FP_QUARANTINE); assert(r==ok); if(r){x->dma=0; if(x->state==FP_QUARANTINE)x->state=FP_DIRTY;} } break;
            case 7: { int r=fp_retire(&p,l); int ok=x->state==FP_OWNED&&!x->mapped&&!x->loan; assert(r==ok); if(r)x->state=x->dma?FP_QUARANTINE:FP_DIRTY; } break;
            case 8: { int r=fp_scrub_lease(&p,l); int ok=x->state==FP_DIRTY; assert(r==ok); if(r){ *x=(M){FP_ZERO,0,0,0,0,0,0,0}; held[h]=held[--nheld]; } } break;
            case 9: { uint64_t bo=1+rnd(3); uint64_t t=fp_loan_grant(&p,l,bo); int ok=x->state==FP_OWNED&&!x->mapped&&!x->dma&&!x->loan&&bo!=l.owner&&l.owner!=RECOV; assert(!!t==ok); if(t){x->loan=t;x->borrower=bo;} } break;
            case 10: { if(x->loan){ if(!x->lmapped){ assert(fp_loan_map(&p,l,x->borrower,x->loan)); x->lmapped=1;} else { assert(fp_loan_unmapped(&p,l,x->borrower,x->loan)); x->lmapped=0; } } } break;
            case 11: { int r=fp_loan_revoke(&p,l,x->loan); int ok=x->state==FP_OWNED&&x->loan&&!x->lmapped; assert(r==ok); if(r)x->loan=x->borrower=0; } break;
            }
            { fp_lease q; int ok=fp_lease_at(&p,i,l.owner,&q); assert(ok==(m[i].state==FP_OWNED&&m[i].owner==l.owner)); if(ok) assert(q.serial==m[i].serial); }
        }
        if(rnd(50)==0){ (void)fp_scrub(&p,1+rnd(8)); for(unsigned h=0;h<nheld;){ fp_record r; if(!fp_info(&p,held[h],&r)){ m[held[h].index]=(M){FP_ZERO,0,0,0,0,0,0,0}; held[h]=held[--nheld]; } else h++; } }
        if(N<=96 || it%97==0) check();
    }
    check();
    printf("Frame pool model: %u frames, %lu operations, seed %llu, runs equal the model PASS\n",(unsigned)N,iters,(unsigned long long)seed);
}
