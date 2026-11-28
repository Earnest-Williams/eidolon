#include "probe_shell.h"

static int equal(const char *x, const char *y) {
    while (*x && *x == *y) { ++x; ++y; }
    return *x == *y;
}

probe_action probe_shell_feed(probe_shell *s, uint8_t code) {
    static const char keys[128] = {
        [0x10]='Q',[0x11]='W',[0x12]='E',[0x13]='R',[0x14]='T',
        [0x15]='Y',[0x16]='U',[0x17]='I',[0x18]='O',[0x19]='P',
        [0x1e]='A',[0x1f]='S',[0x20]='D',[0x21]='F',[0x22]='G',
        [0x23]='H',[0x24]='J',[0x25]='K',[0x26]='L',[0x2c]='Z',
        [0x2d]='X',[0x2e]='C',[0x2f]='V',[0x30]='B',[0x31]='N',[0x32]='M'
    };
    if (s->extended) { --s->extended; return PS_NONE; }
    if (code == 0xe0 || code == 0xe1) {
        s->extended = code == 0xe0 ? 1 : 5;
        return PS_NONE;
    }
    if (code & 0x80) return PS_NONE;
    if (code == 0x1c) {
        probe_action a = PS_UNKNOWN;
        if (s->overflow) a = PS_TOO_LONG;
        else if (!s->n) a = PS_PROMPT;
        else if (equal(s->line,"HELP")) a = PS_HELP;
        else if (equal(s->line,"FACTS")) a = PS_FACTS;
        else if (equal(s->line,"CHECK")) a = PS_CHECK;
        else if (equal(s->line,"CLEAR")) a = PS_CLEAR;
        else if (equal(s->line,"PARK")) a = PS_PARK;
        s->n = s->overflow = 0;
        s->line[0] = 0;
        return a;
    }
    if (code == 1) {
        s->n = s->overflow = 0;
        s->line[0] = 0;
        return PS_EDIT;
    }
    if (code == 0x0e) {
        if (s->n && !s->overflow) { s->line[--s->n] = 0; return PS_EDIT; }
        return PS_NONE;
    }
    if (keys[code] && !s->overflow) {
        if (s->n == PROBE_LINE_CAP) s->overflow = 1;
        else { s->line[s->n++] = keys[code]; s->line[s->n] = 0; }
        return PS_EDIT;
    }
    return PS_NONE;
}
