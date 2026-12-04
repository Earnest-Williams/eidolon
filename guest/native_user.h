#ifndef EIDOLON_NATIVE_USER_H
#define EIDOLON_NATIVE_USER_H
#include "guest_abi.h"
#include "runtime.h"

/* The prototype native x86-64 process ABI. No Linux flags or errno. */
enum { EN_PAGE=4096 };
#ifdef __cplusplus
extern "C" {
#define EN_NORETURN [[noreturn]]
#else
#define EN_NORETURN _Noreturn
#endif
int en_startup(uint64_t record,gu_startup *out);
int en_cap(const gu_startup *,uint64_t kind,uint64_t *handle);
int en_cap_read(uint64_t handle,uint64_t offset,void *out,size_t n,size_t *got);
uint64_t en_thread_start(void (*)(uint64_t),uint64_t);
uint64_t en_spawn(const gu_spawn_request *);
unsigned en_child_wait(uint64_t,unsigned,gu_child_status *);
int en_child_end(uint64_t);
int en_child_close(uint64_t);
uint64_t en_call(uint64_t op,uint64_t a,uint64_t b,uint64_t c);
int en_write(const void *,size_t);
/* -1: overlong, with a bounded prefix; -2: unsupported, no prefix. */
int en_line(char [GU_LINE_BYTES],unsigned prompt);
int en_health(gu_health *);
int en_storage(const ei_request *,ei_reply *);
/* 1 with the time, 0 when that clock is unavailable. */
int en_clock(unsigned which,gu_time *);
/* 1 with n conditioned entropy bytes (n <= GU_RANDOM_MAX), 0 otherwise. */
int en_random(void *,size_t n);
/* GU_KEY: capture (1 when a keyboard exists), next key within wait_ms
   (1 with *out), layout (0 US, 1 UK). */
int en_key_capture(int on);
int en_key_next(unsigned wait_ms,gu_key *out);
int en_key_layout(void);
void *en_map(uint64_t,size_t);
int en_unmap(void *,size_t);
EN_NORETURN void en_exit(unsigned);
typedef struct { uint64_t registers[8]; uint32_t mxcsr; uint16_t x87_control; } en_jump;
int en_setjmp(en_jump *) __attribute__((returns_twice));
EN_NORETURN void en_longjmp(const en_jump *,int);
#undef EN_NORETURN
#ifdef __cplusplus
}
#endif
#endif
