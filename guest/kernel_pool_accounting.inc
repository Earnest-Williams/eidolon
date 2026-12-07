#ifdef EIDOLON_AP_EXEC
static unsigned pool_affinity(const gu_sandbox *sandbox,int *lendable) {
    unsigned allowed=UINT32_MAX;
    const gu_sandbox *toward=0;
    for(const gu_sandbox *s=sandbox;s;toward=s,s=s->launch.parent) {
        if(s->launch.carved) {
            allowed&=s->launch.carved;
            *lendable=0;
        }
        for(unsigned i=0;i<PROCESS_CHILDREN;i++) {
            const process_child *c=&process_children[i];
            if(c->state==CHILD_LIVE && c->parent==s && &c->sandbox!=toward && c->sandbox.launch.carved) {
                allowed&=~c->sandbox.launch.carved;
                *lendable=0;
            }
        }
    }
    return allowed;
}
static unsigned pool_carves(unsigned id,const gu_sandbox *root) {
    unsigned mask=0;
    for(unsigned i=0;i<PROCESS_CHILDREN;i++) {
        const process_child *c=&process_children[i];
        if(c->state==CHILD_LIVE && (!root || c->sandbox.launch.root==root) &&
           worker_pool(&c->sandbox)==id)
            mask|=c->sandbox.launch.carved;
    }
    return mask;
}
static gu_sandbox *pool_quota_owner(gu_sandbox *s) {
    while(s->launch.parent && !s->launch.quota_share) s=s->launch.parent;
    return s;
}
static unsigned pool_quota_children(const gu_sandbox *parent,uint64_t epoch) {
    unsigned quota=0;
    for(unsigned i=0;i<PROCESS_CHILDREN;i++) {
        const process_child *c=&process_children[i];
        if(c->state==CHILD_LIVE && c->parent==parent && c->sandbox.launch.quota_start<=epoch)
            quota+=c->sandbox.launch.quota_share;
    }
    return quota;
}
static unsigned pool_quota_capacity(gu_sandbox *account,unsigned pool,uint64_t epoch) {
    const launch_state *l=&account->launch;
    if(epoch<l->quota_start) return 0;
    const unsigned assigned=l->quota_share?l->quota_share:core_pools.pools[pool].quota;
    const unsigned children=pool_quota_children(account,epoch);
    return children<assigned?(assigned-children)*(CP_PERIOD_TICKS/CP_MILLI):0;
}
static int pool_has_quota_carve(unsigned id,const gu_sandbox *root) {
    for(unsigned i=0;i<PROCESS_CHILDREN;i++) {
        const process_child *c=&process_children[i];
        if(c->state==CHILD_LIVE && c->sandbox.launch.quota_share &&
           (!root || c->sandbox.launch.root==root) && worker_pool(&c->sandbox)==id)
            return 1;
    }
    return 0;
}
#endif
