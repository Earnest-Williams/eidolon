#ifndef EIDOLON_BROKER_H
#define EIDOLON_BROKER_H
#include "guest_abi.h"
enum { B_LINE=32, B_OUTPUT, B_REQUEST, B_REPLY, B_STAGE, B_COMMIT, B_EXIT };
enum { B_OPEN=1, B_READ, B_ADD, B_QUERY, B_SWAP, B_PROBE, B_STAT, B_CLOSE, B_FS_DISPATCH, B_FRESH, B_RESUME, B_SCOPE };
enum { B_OK, B_ABSENT, B_STALE, B_CONFLICT, B_RETRY, B_REFUSED, B_STORAGE, B_LIMIT, B_RESYNC };
enum { B_BEFORE=1, B_AFTER=2 };
enum { B_PATH=72, B_DATA=160, B_SCOPE_TEXT=49 };
typedef struct {
    uint64_t op, id, delta, handle, fault, rc, value, existing;
    char text[GU_LINE_BYTES];
    uint64_t n;
    char path[B_PATH];
    uint8_t data[B_DATA];
} b_message;
#ifndef B_USER
#include "runtime.h"
#include "../src/efs.h"
#ifdef EIDOLON_BROKER_CLIENT_LEASES
#include "frame_pool.h"
enum { B_TASK_FRAMES=6 };
#ifdef EIDOLON_NATIVE_BROKER
enum { B_TASK_PT=B_TASK_FRAMES, B_TASK_RX=B_TASK_PT+1 };
_Static_assert(B_TASK_RX+FP_NATIVE_BROKER_CODE_FRAMES==FP_NATIVE_BROKER_SLOT_FRAMES,
               "broker backing budget");
#endif
#endif
typedef struct {
    struct frame frame;
#ifdef EIDOLON_BROKER_CLIENT_LEASES
    uint64_t frame_owner;
    unsigned frames_started;
#ifdef EIDOLON_NATIVE_BROKER
    unsigned image_pages;
    fp_lease leases[FP_NATIVE_BROKER_SLOT_FRAMES];
#else
    fp_lease leases[B_TASK_FRAMES];
#endif
    uint8_t *mail;
#else
    _Alignas(4096) uint8_t mail[8192], stack[16384];
#endif
    _Alignas(64) uint8_t fx[832]; /* GU_FX_BYTES */
} b_task;
/* The last b_enter's timer: armed count, count read back after arming,
   count on return, IRR|ISR<<1 of vector 64 before arming, and the exit
   vector. For diagnostics (EIDOLON_BROKER_PROBE_FAIL). */
extern unsigned b_timer_trace[5];
#ifdef EIDOLON_NATIVE_BROKER
int b_start(b_task *,const uint8_t *image,size_t size);
int b_enter(b_task *,unsigned *);
#else
void b_start(b_task *);
int b_enter(b_task *,uint8_t *,unsigned,unsigned *);
#endif
#ifdef EIDOLON_BROKER_CLIENT_LEASES
void b_stop(b_task *);
#endif
enum { B_CPU_TICKS=8000000, B_INPUT_TRAPS=256 };
unsigned b_line(char *);
/* Resident-only service interface. The caller owns the zero-initialized
   mount object for the broker's boot lifetime. Lane is assigned by the
   resident rather than supplied by the guest. The mailbox may alias its
   response; the service copies the request before dispatch. */
int b_service_start(efs *,efs_device,const uint8_t [16]);
void b_service_request(unsigned lane,b_message *mailbox);
#ifdef EIDOLON_NATIVE_BROKER
void b_service_forget_handles(unsigned lane);
#if EIDOLON_NATIVE_BROKER_TEST
#ifdef EIDOLON_NATIVE_BROKER_FS
void b_service_fixture_swap(unsigned);
/* Stop the slot without re-entering storage inside a publication hook. */
void b_service_fs_fixture_stop(void);
#else
void b_service_fixture_lose_root(void);
#endif
#endif
int b_service_fs_ready(void);
int b_service_fs_begin(unsigned op,unsigned cut);
int b_service_fs_end(unsigned op,unsigned cut);
#endif
#ifdef EIDOLON_GUEST_NATIVE
/* Defined by the native kernel. Mount clears the EidolonFS entropy and
   clock providers, so every successful mount binds the kernel's again. */
void gk_bind_storage(efs *);
#endif
#ifndef EIDOLON_BROKER_SERVICE_ONLY
_Noreturn void b_run(efs_device,const uint8_t [16]);
#endif
#endif
#endif
