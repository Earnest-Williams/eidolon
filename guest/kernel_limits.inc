/* System-only admission policy. The controller serializes admissions and
   policy changes. Workers retain their own copy of the admitted budgets. */
enum { LIM_DEFAULT, LIM_MAX, LIM_MEMORY, LIM_MEMORY_MAX, LIM_COMPILER,
       LIM_WORKSPACE, LIM_REPLAY, LIM_COUNT };
static const char *const limit_names[LIM_COUNT]={
    "launch.time.default","launch.time.maximum","launch.memory.default",
    "launch.memory.maximum","compiler.time","compiler.workspace","replay.time.maximum"
};
typedef struct { uint64_t revision, value[LIM_COUNT]; } launch_policy;
static launch_policy limits={1,{GU_LAUNCH_TIME_DEFAULT_MS,GU_LAUNCH_TIME_FACTORY_MAX_MS,
    GU_LAUNCH_MEMORY_DEFAULT,GU_LAUNCH_MEMORY_MAX,GU_LAUNCH_TIME_FACTORY_MAX_MS,
    64u*1024*1024,GU_LAUNCH_TIME_FACTORY_MAX_MS}};
static int limits_unreadable;
#define LIMIT_DURATION_MAX (UINT64_MAX/UINT64_C(1000000))
