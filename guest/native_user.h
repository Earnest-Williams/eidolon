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
uint64_t en_call(uint64_t op,uint64_t a,uint64_t b,uint64_t c);
int en_write(const void *,size_t);
/* A rejected overlong input returns -1 and retains the bounded prefix. */
/* -1: overlong, with a bounded prefix; -2: unsupported, no prefix. */
int en_line(char [GU_LINE_BYTES]);
int en_health(gu_health *);
int en_storage(const ei_request *,ei_reply *);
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
