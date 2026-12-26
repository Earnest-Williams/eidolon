/* Not a request after all: give the resume back. Saturating, because a
   period can renew the window (launch_window) while an application
   processor's slice is still out. */
static inline void call_refund(gu_sandbox *sandbox) {
    if(sandbox->call_count) --sandbox->call_count;
}
static void sandbox_discard(gu_sandbox *sandbox) {
#ifdef EIDOLON_MODEL_LINK
    model_cancel(sandbox);
#ifdef EIDOLON_HOST_TOOLS
    tool_cancel(sandbox);
#endif
#endif
#ifdef EIDOLON_GUEST_LUAU
    sandbox->package_source.view=0;
#endif
#ifdef EIDOLON_GUEST_NATIVE
    (void)sandbox_capture(sandbox,0);
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
    working_copy_close(sandbox);
    clear(&sandbox->file_draft,sizeof(sandbox->file_draft));
    clear(&sandbox->dir_draft,sizeof(sandbox->dir_draft));
#endif
    es_disconnect(&svc,sandbox->owner); sandbox->tx.value=0; sandbox->sealed=0;
}
static inline int launch_expired(gu_sandbox *sandbox) {
#ifdef EIDOLON_LAUNCH_RESIDENT
    return sandbox->launch.active && sandbox->launch.deadline_ns && boot_clock.calibrated &&
           clk_monotonic_ns(&boot_clock)>=sandbox->launch.deadline_ns;
#else
    (void)sandbox;
    return 0;
#endif
}
#ifdef EIDOLON_AP_EXEC
static int resident_ready(gu_sandbox *s,uint64_t now) {
    launch_state *l=&s->launch;
    const uint64_t epoch=now/CP_PERIOD_NS;
    if(l->resident_epoch!=epoch) {
        if(l->resident_periods!=UINT64_MAX) ++l->resident_periods;
        l->resident_epoch=epoch;
        s->call_count=0;
        s->cpu_ticks=l->resident_ticks;
        s->output_budget=GU_RESIDENT_OUTPUT_PER_PERIOD;
    }
    return s->call_count<GU_RESIDENT_CALLS_PER_PERIOD && s->cpu_ticks>=1000 &&
           (CP_PERIOD_NS-now%CP_PERIOD_NS)/CP_TICK_NS>=1000;
}
#endif
static void fault(gu_sandbox *sandbox,const char *reason) {
    worker_line_end(sandbox);
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(sandbox->launch.active) sandbox->launch.reason=reason;
#endif
    sandbox_discard(sandbox);
    KLOG_BEGIN(LOG_KERNEL,LOG_WARN);
    serial_write("EIDOLON_GUEST_REVOKED "); serial_write(reason); serial_write("\n");
    KLOG_END();
}
static void done(gu_sandbox *sandbox) {
    worker_line_end(sandbox);
    if((sandbox->tx.value && sandbox->sealed)
#ifdef EIDOLON_NATIVE_BROKER_FS
       || sandbox->file_draft.sealed || sandbox->dir_draft.sealed
#endif
    ) serial_write("EIDOLON_GUEST_DRAFT_READY controller commit or discard\n");
    else { sandbox_discard(sandbox); serial_write("EIDOLON_GUEST_EXIT no sealed draft\n"); }
}
