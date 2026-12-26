#ifndef EIDOLON_LAUNCH_H
#define EIDOLON_LAUNCH_H
#include <stdint.h>
#include "job_table.h"
#include "tool_link.h"

enum {
    GU_RESIDENT_CPU_DEFAULT_MS=10,
    GU_RESIDENT_CPU_MAX_MS=50,
    GU_RESIDENT_CALLS_PER_PERIOD=1024,
    GU_RESIDENT_OUTPUT_PER_PERIOD=1024
};
/* Test builds only (EIDOLON_LAUNCH_TEST): a call that answers with the
   time-stamp counter and that replay deliberately does not serve, so the
   replay gate (R3) has a leak it must catch. */
enum { GU_TEST_LEAK=99 };
/* The period that renews a launch's call window and output share; the
   core pools' accounting period. */
#define GU_LAUNCH_PERIOD_NS UINT64_C(100000000)

enum { GU_LAUNCH_VERSION=1,
       GU_ARG_COUNT_MAX=8, GU_ARG_BYTES_MAX=64, GU_ARG_TOTAL_MAX=256,
       GU_LAUNCH_TIME_DEFAULT_MS=2000, GU_LAUNCH_TIME_FACTORY_MAX_MS=60000,
       GU_LAUNCH_MEMORY_DEFAULT=1024*1024,
       /* What a program can map: [0x60800000, 0x80000000). */
       GU_LAUNCH_MEMORY_MAX=504*1024*1024,
       GU_LAUNCH_CAPS_MAX=13, GU_LAUNCH_FILES_MAX=2, GU_LAUNCH_RECEIPTS=4,
       /* One read-only directory grant, and at most this many files opened
          through it and held at once. */
       GU_LAUNCH_DIRS_MAX=1, GU_LAUNCH_OPEN_MAX=4, GU_LAUNCH_WRITES_MAX=1 };
enum { GU_CAP_CONSOLE=1, GU_CAP_INPUT=2, GU_CAP_CLOCK=4, GU_CAP_RANDOM=8,
       GU_CAP_FILE_READ=16, GU_CAP_SPAWN=32, GU_CAP_THREADS=64, GU_CAP_DIR_READ=128,
       GU_CAP_FILE_WRITE=256 };
/* GU_CAP_WRITE modes. */
enum { GU_WRITE_REPLACE=0, GU_WRITE_AT=1, GU_WRITE_APPEND=2 };
enum { GU_PUBLISH_DRAFT=45, GU_PUBLISH_DENIED=0, GU_PUBLISH_DONE=1,
       GU_PUBLISH_PENDING=2, GU_PUBLISH_REFUSED=3, GU_PUBLISH_UNKNOWN=4 };
/* One entry of a granted directory, as GU_DIR_ENTRY writes it to the
   mailbox. generation is the storage generation the entry was read from:
   a listing that sees it change part-way should start again. The name is
   one path component, not NUL-terminated beyond name_length. */
enum { GU_DIR_NAME_MAX=72, GU_DIR_FILE=1, GU_DIR_DIRECTORY=2 };
typedef struct {
    uint64_t generation, size;
    uint32_t kind, name_length;
    char name[GU_DIR_NAME_MAX];
} gu_dir_entry;
enum { GU_CHILD_EXIT=1, GU_CHILD_FAULT, GU_CHILD_TIMEOUT, GU_CHILD_OOM, GU_CHILD_ENDED };
enum { GU_CHILD_REFUSED=0, GU_CHILD_PENDING=1, GU_CHILD_COMPLETE=2 };
typedef struct {
    uint64_t executable, time_ms, memory_bytes, capabilities;
    uint64_t files[GU_LAUNCH_FILES_MAX];
    uint64_t dedicated_subset, weight, quota_subset;
} gu_spawn_request;
typedef struct { uint64_t receipt, reason, status; } gu_child_status;
typedef struct { uint64_t kind, handle; } gu_cap;
typedef struct {
    uint64_t version, argc, argv;
    uint64_t time_ms, memory_bytes;
    uint64_t caps, ncaps;
} gu_startup;
#endif
