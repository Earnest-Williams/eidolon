#ifdef EIDOLON_AP_EXEC
#include "../src/ap_probe.h"
#include "../src/core_pool.h"
#endif
#include "guest_abi.h"
#include "console_invisible.h"
#include "model_link.h"
#ifdef EIDOLON_CONVERSATION
#include "conversation.h"
#endif
#ifdef EIDOLON_NATIVE_BROKER_FS
#include "native_fs_receipt.h"
#include "../src/hash.h"
#endif
#include "runtime.h"
#ifdef EIDOLON_BUILD_HANDOFF
#include "build_handoff.h"
#include "../src/hash.h"
#endif
#ifdef EIDOLON_GUEST_NATIVE
#include "byte_ops.h"
#include "../src/clock.h"
#include "../src/entropy.h"
#ifdef EIDOLON_GUEST_NATIVE
#include "../src/console.h"
#include "../src/display.h"
#include "../src/keyboard.h"
#include "../src/usb_keyboard.h"
#include "../src/log.h"
#include "../src/ioapic.h"
#include "../src/crash_policy.h"
#include "../src/hpet.h"
#include "../src/nvme.h"
#include "../src/settings.h"
#endif
#endif
#ifdef EIDOLON_PKG_CODECS
#include "object_codec.h"
#ifdef EIDOLON_PKG_RECODE
#include "../shell/eid_object.h"
#endif
#endif
#if defined(EIDOLON_BROKER) || defined(EIDOLON_NATIVE_BROKER)
#include "broker.h"
#endif
#if defined(EIDOLON_BROKER_CLIENT_LEASES) || defined(EIDOLON_FRAME_SEED)
#include "frame_seed.h"
#endif
#ifdef EIDOLON_FRAME_FIXTURE
#include "frame_pool.h"
#endif
#ifdef EIDOLON_GUEST_LUAU
#include "../shell/eid_package.h"
#endif
#include "../shell/eid_dispatch.h"
#include "../src/handoff.h"
#include "../src/serial.h"
#include "../src/x86_io.h"

#include "kernel_state.inc"
#ifdef EIDOLON_LAUNCH_RESIDENT
#include "kernel_limits.inc"
#endif
#ifdef EIDOLON_RESTORE_POINTS
static int publish_check_target(const char *,const efs_target *);
static uint64_t publish_request(gu_sandbox *);
#endif

#include "kernel_platform.inc"
#include "kernel_vcpu_profile.inc"
#include "kernel_line_editor.inc"
#include "kernel_broker_runner.inc"
#ifdef EIDOLON_BROKER
void efs_fixture(efs_device d,const uint8_t id[16]) {
    if(!platform()) { serial_write("EIDOLON_GUEST_SETUP_FAIL\n"); eidolon_park(); }
    b_run(d,id);
}
#else
#include "kernel_worker_console.inc"
#include "kernel_directory_paths.inc"
#include "kernel_launch_capabilities.inc"
#include "kernel_sandbox_lifecycle.inc"
#include "kernel_worker_storage.inc"
#include "kernel_worker_start.inc"
#include "kernel_instruction_policy.inc"
#include "kernel_record.inc"
#include "kernel_replay.inc"
#include "kernel_replay_check.inc"
#include "kernel_ap_execution.inc"

#include "kernel_worker_slice.inc"

#ifdef EIDOLON_CONVERSATION
#include "conversation.inc"
#endif
#include "kernel_worker_dispatch.inc"
#include "kernel_worker_release.inc"
#include "kernel_package_commands.inc"
#include "kernel_working_copy_commands.inc"
#ifdef EIDOLON_GUEST_NATIVE
#include "kernel_native_io.inc"
#include "kernel_crash.inc"
#include "kernel_native_console.inc"
#include "kernel_storage_commands.inc"
#ifdef EIDOLON_LAUNCH_RESIDENT
#include "kernel_launch_reporting.inc"
#ifdef EIDOLON_CONVERSATION
#include "kernel_conversation_console.inc"
#endif
#include "kernel_process_threads.inc"

#include "kernel_pool_accounting.inc"
#include "kernel_process_scheduler.inc"

#ifdef EIDOLON_AP_EXEC
#include "kernel_background_schedule.inc"
#include "kernel_job_table.inc"
#include "kernel_pool_commands.inc"
#include "kernel_background_commands.inc"
#endif
#include "kernel_launch_command.inc"
#endif /* EIDOLON_LAUNCH_RESIDENT */
#include "kernel_system_publication.inc"
#ifdef EIDOLON_LAUNCH_RESIDENT
#include "kernel_limits_commands.inc"
#endif
#include "kernel_settings.inc"
#ifdef EIDOLON_RESTORE_POINTS
#include "kernel_restore.inc"
#endif
#include "kernel_log_commands.inc"
#include "kernel_native_console_commands.inc"
#else
#define NATIVE_HELP ""
#endif
#include "kernel_controller.inc"

#endif /* EIDOLON_BROKER */
