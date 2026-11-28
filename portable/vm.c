#include "vm.h"

enum { PUSH = 1, ADD = 2, MUL = 3, PRINT = 4, END = 0xff, MAX_STACK = 8, MAX_CODE = 64 };

static uint16_t read_word(const uint8_t *p) {
    return (uint16_t)((unsigned)p[0] | ((unsigned)p[1] << 8));
}

/* Verify the entire capsule before invoking any service. A deliberately
 * linear first ISA has a static bound on instruction count and stack usage. */
int eid_port_execute(const uint8_t *p, unsigned n, const struct eid_port *host) {
    if (!p || !host || n < 7 || n > MAX_CODE + 6 ||
        p[0] != 'E' || p[1] != 'I' || p[2] != 'D' || p[3] != 1 ||
        p[5] != n - 6 || (p[4] & ~EID_PORT_CONSOLE))
        return EID_PORT_FORMAT;
    unsigned depth = 0, effects = 0, ended = 0;
    for (unsigned i = 6; i < n;) {
        switch (p[i++]) {
        case PUSH:
            if (n - i < 2 || depth == MAX_STACK) return EID_PORT_FORMAT;
            ++depth;
            i += 2;
            break;
        case ADD: case MUL:
            if (depth < 2) return EID_PORT_FORMAT;
            --depth;
            break;
        case PRINT:
            if (!depth) return EID_PORT_FORMAT;
            --depth;
            effects |= EID_PORT_CONSOLE;
            break;
        case END:
            if (i != n || depth) return EID_PORT_FORMAT;
            ended = 1;
            break;
        default: return EID_PORT_FORMAT;
        }
    }
    if (!ended || effects != p[4]) return EID_PORT_FORMAT;
    if ((effects & ~host->capabilities) || (effects && !host->character))
        return EID_PORT_CAP;

    uint16_t stack[MAX_STACK];
    for (unsigned i = 6; i < n;) {
        unsigned op = p[i++];
        if (op == PUSH) {
            stack[depth++] = read_word(p+i);
            i += 2;
        } else if (op == ADD || op == MUL) {
            uint32_t b = stack[--depth], a = stack[depth-1];
            if (op == ADD) a += b;
            else if (host->multiply) a = host->multiply(a,b);
            else {
                uint32_t out = 0;
                for (unsigned j = 0; j < 16; ++j) {
                    if (b & 1) out += a;
                    b >>= 1;
                    a <<= 1;
                }
                a = out;
            }
            stack[depth-1] = (uint16_t)a;
        } else if (op == PRINT) {
            unsigned v = stack[--depth];
            for (unsigned j = 0; j < 4; ++j)
                if (!host->character((unsigned char)"0123456789abcdef"[(v >> (12 - 4*j)) & 15]))
                    return EID_PORT_IO;
            if (!host->character('\n')) return EID_PORT_IO;
        }
    }
    return EID_PORT_OK;
}
