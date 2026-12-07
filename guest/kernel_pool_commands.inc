static int pool_other_holder(unsigned id,const gu_sandbox *root) {
    if(root!=&worker_sandbox && worker_sandbox.launch.active && worker_sandbox.launch.pool==id)
        return 1;
    for(unsigned i=0;i<DETACHED_ROOTS;i++)
        if(background[i].id && &background[i].sandbox!=root && background[i].sandbox.launch.pool==id)
            return 1;
    return 0;
}
static void pool_changed(const char *action) {
    serial_write("EIDOLON_POOL_CHANGED ");
    serial_write(action);
    serial_write(" time-ns=");
    serial_dec(clk_monotonic_ns(&boot_clock),1);
    serial_write("\n");
}
static unsigned pool_value(const char **at,uint64_t *value) {
    const char *p=*at;
    while(*p==' ') ++p;
    const char *end=p;
    while(*end && *end!=' ') ++end;
    if(!launch_decimal(p,(unsigned)(end-p),value)) return 0;
    while(*end==' ') ++end;
    *at=end;
    return 1;
}
static void pool_command(const char *cmd) {
    if(equals(cmd,"show")) {
        serial_write("EIDOLON_POOL_CORES usable=");
        serial_hex_width(core_pools.usable,core_pools.usable>255?4:2);
        serial_write(" shared="); serial_hex_width(core_pools.shared,core_pools.shared>255?4:2); serial_write("\n");
        for(unsigned i=1;i<CP_POOLS;i++) {
            const cp_pool *p=&core_pools.pools[i];
            if(!p->kind) continue;
            serial_write("EIDOLON_POOL id="); serial_dec(i,1);
            if(p->kind==CP_DEDICATED) {
                serial_write(" dedicated="); serial_hex_width(p->mask,p->mask>255?4:2);
            } else {
                serial_write(" milli="); serial_dec(p->quota,1);
                serial_write(" next="); serial_dec(p->next_quota,1);
            }
            serial_write(" flags="); serial_dec(p->flags,1); serial_write("\n");
        }
        return;
    }
    const char *p=cmd;
    while(*p && *p!=' ') ++p;
    const unsigned verb=(unsigned)(p-cmd);
    uint64_t a=0,b=0;
    if(!pool_value(&p,&a)) goto refuse;
    if(launch_is(cmd,verb,"shared") && !*p) {
        if(a<=UINT32_MAX && cp_set_shared(&core_pools,(unsigned)a)) { pool_changed("shared"); return; }
        goto refuse;
    }
    if(launch_is(cmd,verb,"drop") && !*p) {
        if(!a || a>=CP_POOLS || (pool_runnable_mask()&(1u<<(unsigned)a))) goto refuse;
        for(unsigned i=0;i<ap_resident_count();i++) if(ap_slices[i].owner && ap_slices[i].pool_slice.id==a)
            goto refuse;
        if(cp_drop(&core_pools,(unsigned)a)) { pool_changed("drop"); return; }
        goto refuse;
    }
    if(!pool_value(&p,&b)) goto refuse;
    if((launch_is(cmd,verb,"move") || launch_is(cmd,verb,"weight")) && !*p) {
        if(!a || !b) goto refuse;
        for(unsigned i=0;i<DETACHED_ROOTS;i++) if(background[i].id==a) {
            launch_state *l=&background[i].sandbox.launch;
            if(!l->pool) goto refuse;
            if(launch_is(cmd,verb,"move")) {
                if(b>=CP_POOLS || !core_pools.pools[b].kind ||
                   pool_has_quota_carve(l->pool,&background[i].sandbox) ||
                   pool_has_quota_carve((unsigned)b,0) || pool_carves((unsigned)b,0)) goto refuse;
                const unsigned carved=pool_carves(l->pool,&background[i].sandbox);
                if(carved && (core_pools.pools[b].kind!=CP_DEDICATED ||
                              pool_other_holder((unsigned)b,&background[i].sandbox) ||
                              (carved&~core_pools.pools[b].mask) || carved==core_pools.pools[b].mask))
                    goto refuse;
                l->pool=(unsigned)b;
                pool_changed("move");
                return;
            }
            if(b>1024) goto refuse;
            l->weight=(unsigned)b;
            pool_changed("weight");
            return;
        }
        goto refuse;
    }
    if(!a || a>=CP_POOLS || b>UINT32_MAX) goto refuse;
    if(launch_is(cmd,verb,"dedicated")) {
        const unsigned flags=!*p?CP_LEND|CP_BORROW:
                             equals(p,"isolated")?CP_ISOLATED:equals(p,"fixed")?0:
                             equals(p,"lend")?CP_LEND:equals(p,"borrow")?CP_BORROW:UINT32_MAX;
        const unsigned carved=pool_carves((unsigned)a,0);
        if((!carved || ((carved&~(unsigned)b)==0 && carved!=(unsigned)b)) &&
           cp_set_dedicated(&core_pools,(unsigned)a,(unsigned)b,flags)) {
            pool_changed("dedicated");
            return;
        }
    } else if(launch_is(cmd,verb,"quota")) {
        if(pool_has_quota_carve((unsigned)a,0)) goto refuse;
        const unsigned flags=!*p?CP_BORROW:equals(p,"fixed")?0:UINT32_MAX;
        if(cp_set_quota(&core_pools,(unsigned)a,(unsigned)b,flags,clk_monotonic_ns(&boot_clock))) {
            pool_changed("quota");
            return;
        }
    }
refuse:
    serial_write("EIDOLON_POOL_REFUSED invalid-or-busy\n");
}
