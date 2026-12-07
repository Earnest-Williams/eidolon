#ifndef EIDOLON_CONVERSATION_H
#define EIDOLON_CONVERSATION_H
#include <stdint.h>

enum { GU_CONVERSATION_OPEN=27, GU_CONVERSATION_APPEND=28, GU_CONVERSATION_READ=29,
       GU_CAP_CONVERSATION=2048 };
enum { GU_CONVERSATION_NAME_MAX=32, GU_CONVERSATION_TEXT_MAX=2048,
       GU_CONVERSATION_AGENT=1, GU_CONVERSATION_OPERATOR=2 };
#define GU_CONVERSATION_ERROR UINT64_MAX

typedef struct {
    uint64_t sequence, utc_ns;
    uint8_t executable[16];
    uint32_t author, length;
} gu_conversation_entry;
#endif
