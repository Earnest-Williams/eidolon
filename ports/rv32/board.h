#ifndef EIDOLON_RV32_BOARD_H
#define EIDOLON_RV32_BOARD_H

/* Shared kernel consumes a console, not peripheral addresses. All routines
   are bounded. putc returns 0 when output cannot complete. */
extern const char rv32_board_name[];
int rv32_board_init(void);
int rv32_board_putc(unsigned char byte);

#endif
