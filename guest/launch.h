#ifndef EIDOLON_LAUNCH_H
#define EIDOLON_LAUNCH_H
#include <stdint.h>

enum { GU_LAUNCH_VERSION=1,
       GU_ARG_COUNT_MAX=8, GU_ARG_BYTES_MAX=64, GU_ARG_TOTAL_MAX=256,
       GU_LAUNCH_TIME_DEFAULT_MS=2000, GU_LAUNCH_TIME_MAX_MS=60000,
       GU_LAUNCH_MEMORY_DEFAULT=1024*1024, GU_LAUNCH_MEMORY_MAX=40*1024*1024,
       GU_LAUNCH_CAPS_MAX=8, GU_LAUNCH_FILES_MAX=2, GU_LAUNCH_RECEIPTS=4 };
enum { GU_CAP_CONSOLE=1, GU_CAP_INPUT=2, GU_CAP_CLOCK=4, GU_CAP_RANDOM=8,
       GU_CAP_FILE_READ=16 };
typedef struct { uint64_t kind, handle; } gu_cap;
typedef struct {
    uint64_t version, argc, argv;
    uint64_t time_ms, memory_bytes;
    uint64_t caps, ncaps;
} gu_startup;
#endif
