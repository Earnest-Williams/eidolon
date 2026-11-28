#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "native_user.h"

extern const unsigned char __native_text_start[],__native_text_end[],__native_eh_hdr[];
/* libgcc's static unwinder finds exactly one immutable linked image. */
int _dl_find_object(void *address,struct dl_find_object *out) {
    uintptr_t a=(uintptr_t)address;
    if(a<(uintptr_t)__native_text_start || a>=(uintptr_t)__native_text_end) return -1;
    memset(out,0,sizeof(*out));
    out->dlfo_map_start=(void *)__native_text_start;
    out->dlfo_map_end=(void *)__native_text_end;
    out->dlfo_eh_frame=(void *)__native_eh_hdr;
    return 0;
}

/* Single-thread exception state for libsupc++; no loader or TLS. */
static struct { void *caught; unsigned uncaught; } eh;
void *__cxa_get_globals(void) { return &eh; }
void *__cxa_get_globals_fast(void) { return &eh; }
void *__dso_handle=&__dso_handle;
int __cxa_atexit(void (*fn)(void *),void *arg,void *dso) {
    // Whole-worker teardown discards memory; no external destructor authority.
    (void)fn; (void)arg; (void)dso;
    return 0;
}

/* Existing GCC's archive uses this to avoid atomics in a single-thread process. */
char __libc_single_threaded=1;

#include <errno.h>
#include <pthread.h>

/* Archive synchronization ABI for this one-thread worker. The static
 * compiler runtime never needs to wait for another thread. */
int pthread_mutex_lock(pthread_mutex_t *m) {
    if(m->__data.__lock) return EDEADLK;
    m->__data.__lock=1;
    return 0;
}
int pthread_mutex_unlock(pthread_mutex_t *m) {
    if(m->__data.__lock!=1) return EPERM;
    m->__data.__lock=0;
    return 0;
}
int pthread_cond_broadcast(pthread_cond_t *c) { (void)c; return 0; }
int pthread_cond_wait(pthread_cond_t *c,pthread_mutex_t *m) {
    (void)c; (void)m; return ENOTSUP;
}
int pthread_once(pthread_once_t *once,void (*init)(void)) {
    if(*once==2) return 0;
    if(*once) return EDEADLK;
    *once=1;
    init();
    *once=2;
    return 0;
}

/* Native has one locale, no environment or external translation catalog. */
char *getenv(const char *name) { (void)name; return NULL; }
char *secure_getenv(const char *name) { (void)name; return NULL; }
char *gettext(const char *msg) { return (char *)msg; }
char *dgettext(const char *domain,const char *msg) { (void)domain; return (char *)msg; }
char *dcgettext(const char *domain,const char *msg,int category) {
    (void)domain; (void)category; return (char *)msg;
}
char *dcngettext(const char *domain,const char *one,const char *many,unsigned long n,int category) {
    (void)domain; (void)category; return (char *)(n==1?one:many);
}
