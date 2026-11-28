#ifndef EIDOLON_PROBE_SHELL_H
#define EIDOLON_PROBE_SHELL_H

#include <stdint.h>

enum { PROBE_LINE_CAP = 20 };
typedef struct {
    char line[PROBE_LINE_CAP + 1];
    unsigned n, overflow, extended;
} probe_shell;

typedef enum {
    PS_NONE, PS_EDIT, PS_PROMPT, PS_HELP, PS_FACTS, PS_CHECK,
    PS_CLEAR, PS_PARK, PS_UNKNOWN, PS_TOO_LONG
} probe_action;

/* Consume one translated Set 1 byte. This layer never touches hardware. */
probe_action probe_shell_feed(probe_shell *, uint8_t);

#endif
