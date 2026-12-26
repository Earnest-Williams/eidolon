static int equals(const char *a,const char *b) {
    while(*a && *a==*b) { ++a; ++b; }
    return *a==*b;
}
#ifdef EIDOLON_NATIVE_BROKER_FS
static void working_copy_close(gu_sandbox *sandbox) {
    if(sandbox->working_copy_snapshot) (void)efs_lease_close(&fs,sandbox->working_copy_snapshot);
    sandbox->working_copy_snapshot=0;
}
#endif
/* A worker's last output byte was not a newline. Resident lines that
   follow (denials, revocations, exits) must start on their own row, so a
   program's text never fuses with an EIDOLON_* line a reader parses. */
#ifdef EIDOLON_AP_EXEC
static int worker_output_line(gu_sandbox *sandbox) {
    launch_state *l=&sandbox->launch;
    int ok=1;
    for(unsigned i=0;i<l->out_line_n;i++)
        if(!serial_put_checked(l->out_line[i])) { ok=0; break; }
    l->out_line_n=0;
    return serial_put_checked('\n') && ok;
}
#endif
static void worker_line_end(gu_sandbox *sandbox) {
#ifdef EIDOLON_AP_EXEC
    if(sandbox->launch.detached && sandbox->launch.out_line_n) {
        (void)worker_output_line(sandbox);
        return;
    }
#endif
    if(sandbox->output_mid_line) { serial_write("\n"); sandbox->output_mid_line=0; }
}
