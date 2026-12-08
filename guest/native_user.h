#ifndef EIDOLON_NATIVE_USER_H
#define EIDOLON_NATIVE_USER_H
#include "guest_abi.h"
#include "runtime.h"
#include "model_link.h"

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
/* Directory grants. path is relative to the granted directory (n bytes, no
   NUL needed; n = 0 lists the directory itself). en_dir_entry returns 1
   with the index-th entry, 0 past the end or on refusal; en_dir_open
   returns a new file handle for en_cap_read, or 0; en_cap_close releases
   a file handle. */
int en_dir_entry(uint64_t dir,const char *path,size_t n,uint64_t index,gu_dir_entry *out);
uint64_t en_dir_open(uint64_t dir,const char *path,size_t n);
int en_cap_close(uint64_t handle);
/* Stage the launch's one proposed edit through a write handle: the whole
   new contents (at = 0) or n bytes at offset (at = 1). The controller
   commits or discards it after the program exits. */
int en_cap_write(uint64_t handle,uint64_t offset,const void *data,size_t n,int at);
uint64_t en_thread_start(void (*)(uint64_t),uint64_t);
uint64_t en_spawn(const gu_spawn_request *);
unsigned en_child_wait(uint64_t,unsigned,gu_child_status *);
int en_child_end(uint64_t);
int en_child_close(uint64_t);
uint64_t en_call(uint64_t op,uint64_t a,uint64_t b,uint64_t c);
int en_write(const void *,size_t);
uint64_t en_model_submit(const void *,size_t);
int en_model_read(size_t offset,void *,size_t);
uint64_t en_tool_submit(unsigned kind,const char pin[GU_TOOL_PIN_BYTES],const char *profile,
                        unsigned seconds,const void *patch,size_t size);
unsigned en_tool_read(uint64_t id,uint64_t offset,void *out,size_t size,size_t *got);
void en_tool_close(uint64_t id);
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
