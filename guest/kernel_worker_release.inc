static void worker_release(gu_sandbox *sandbox,const gu_health *health) {
#ifdef EIDOLON_MODEL_LINK
    model_cancel(sandbox);
#ifdef EIDOLON_HOST_TOOLS
    tool_cancel(sandbox);
#endif
#endif
    (void)sandbox; (void)health;
#ifdef EIDOLON_AP_EXEC
    if(sandbox->launch.retain_frames) {
        serial_write("EIDOLON_AP_QUARANTINE retained until reboot\n");
        return;
    }
    if(__atomic_load_n(&sandbox->launch.running_cpus,__ATOMIC_ACQUIRE) ||
       sandbox->launch.reserved_ticks || worker_ap_thread(sandbox,0)) eidolon_park();
#endif
#ifdef EIDOLON_NATIVE_BROKER
    if(!health && launch_storage_session(sandbox)) b_service_forget_handles(0);
#endif
#ifdef EIDOLON_RT_DEMAND
    unsigned live,peak,left;
    uint32_t touched;
    uint64_t incarnation=gu_rt_backing_owner(&sandbox->address_space);
    unsigned image_frames=gu_rt_image_frames(&sandbox->address_space), stack_frames=gu_rt_stack_frames(&sandbox->address_space);
    unsigned control_frames=gu_rt_control_frames(&sandbox->address_space);
    clear(&sandbox->mail_snapshot,sizeof(sandbox->mail_snapshot));
    gu_rt_backing_stats(SPACE_ARGS(sandbox) &live,&peak,&touched);
    gu_rt_backing_reclaim(&sandbox->address_space);
    gu_rt_backing_stats(SPACE_ARGS(sandbox) &left,&peak,&touched);
    if(incarnation) {
        serial_write("EIDOLON_BACKING_RELEASE before=");
        serial_hex(live);
        serial_write(" peak="); serial_hex(peak);
        serial_write(" after="); serial_hex(left);
        serial_write(" extents="); serial_hex(touched);
        serial_write(" owner="); serial_hex(incarnation);
        serial_write("\n");
    }
    if(image_frames) {
        serial_write("EIDOLON_IMAGE_FRAMES_RELEASE before=");
        serial_hex(image_frames);
        serial_write(" after=");
        serial_hex(gu_rt_image_frames(&sandbox->address_space));
        serial_write(" owner=");
        serial_hex(incarnation);
        serial_write("\n");
    }
    if(stack_frames) {
        serial_write("EIDOLON_STACK_FRAMES_RELEASE before=");
        serial_hex(stack_frames);
        serial_write(" after=");
        serial_hex(gu_rt_stack_frames(&sandbox->address_space));
        serial_write(" owner=");
        serial_hex(incarnation);
        serial_write("\n");
    }
    if(control_frames) {
        serial_write("EIDOLON_CONTROL_FRAMES_RELEASE before=");
        serial_hex(control_frames);
        serial_write(" after=");
        serial_hex(gu_rt_control_frames(&sandbox->address_space));
        serial_write(" owner=");
        serial_hex(incarnation);
        serial_write("\n");
    }
    if(left || gu_rt_image_frames(&sandbox->address_space) || gu_rt_stack_frames(&sandbox->address_space) || gu_rt_control_frames(&sandbox->address_space) || gu_rt_cr3(&sandbox->address_space)) eidolon_park();
#endif
}
static int worker(const gu_health *health) {
    gu_sandbox *sandbox=&worker_sandbox;
    int result=WORKER_EXIT;
#ifdef EIDOLON_LAUNCH_RESIDENT
    if(sandbox->launch.managed) return process_schedule(sandbox,&worker_thread);
#endif
    if(worker_begin(sandbox,&worker_thread,health))
        do {
#ifdef EIDOLON_AP_EXEC
            (void)background_tick();
#endif
            result=worker_step(sandbox,&worker_thread,health);
#ifdef EIDOLON_LAUNCH_RESIDENT
            /* A launch that used its period's share waits for the next. */
            if(result==WORKER_PENDING) timed_sleep();
        } while(result==WORKER_RESUME || result==WORKER_BACKED || result==WORKER_PENDING);
#else
        } while(result==WORKER_RESUME || result==WORKER_BACKED);
#endif
    worker_release(sandbox,health);
    return result;
}
