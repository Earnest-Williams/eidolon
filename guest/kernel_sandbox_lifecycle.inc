static void sandbox_discard(gu_sandbox *sandbox) {
#ifdef EIDOLON_GUEST_LUAU
    sandbox->package_source.view=0;
#endif
#ifdef EIDOLON_GUEST_NATIVE
    (void)sandbox_capture(sandbox,0);
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
    workspace_close(sandbox);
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
