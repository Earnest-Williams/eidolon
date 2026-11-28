#include <stddef.h>

/* Freestanding compiler helper; volatile prevents translation back to memcpy. */
void *memcpy(void *restrict dest, const void *restrict src, size_t count) {
    volatile unsigned char *d = dest;
    const unsigned char *s = src;
    for (size_t i = 0; i < count; ++i) d[i] = s[i];
    return dest;
}
