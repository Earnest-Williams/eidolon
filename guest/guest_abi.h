#ifndef EID_GUEST_ABI
#define EID_GUEST_ABI
#include "../shell/eid_ipc.h"
#define GU_CODE UINT64_C(0x100200000)
#define GU_MAIL UINT64_C(0x100204000)
#define GU_STACK UINT64_C(0x100209000)
#define GU_STACK_END UINT64_C(0x10020d000)
enum { GU_SERVICE=1, GU_LINE, GU_OUTPUT, GU_EXIT, GU_BUDGET, GU_HEALTH_INIT, GU_PASTE_LINE };
enum { GU_LINE_BYTES=256, GU_CONSOLE_BYTES=73728, GU_SOFT_TICKS=22500000 };
/* GU_LINE, GU_PASTE_LINE and B_LINE: capacity is overflow; capacity+1
   is unsupported input, already diagnosed by the resident reader. */
#define GU_LINE_REJECTED(capacity) ((capacity)+1u)
/* GU_LINE takes a bounded redraw prompt ID in RDI when console echo is on. */
enum { GU_PROMPT_C, GU_PROMPT_NATIVE_LUAU, GU_PROMPT_CONTINUE,
       GU_PROMPT_NATIVE_VM, GU_PROMPT_NATIVE_PROBE, GU_PROMPT_GLIBC };
typedef struct { char package[17], expression[GU_LINE_BYTES]; } gu_health;
typedef union { ei_request q; ei_reply a; gu_health health; } gu_mail;
#endif
