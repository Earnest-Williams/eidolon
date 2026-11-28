/* VAX-11/780 full VMB disk bootstrap. PC-relative throughout. */
.set PR_SID, 62
.set PR_TXCS, 34
.set PR_TXDB, 35
.set TX_READY, 0x80
.set QIO_READLBN, 33
.set BOOT_PAGES, 16
.set READ_BYTES, (BOOT_PAGES - 1) * 512

.section .text,"ax",@progbits
.globl _start
_start:
    brb rom_entry
/* The DEC disk fields also fall through as a CASEL when full VMB enters at +2. */
    .byte 0xcf, 1
    .word 0, 0
    brb vmb_entry
rom_entry:
    halt                       /* Full VMB is the supported path. */
vmb_entry:
    /* r11 is the VMB restart parameter block. The BQO vector at +52
       supplies a signed offset from the vector to a CALLS entry point. */
    movl 52(%r11), %r7
    addl3 (%r7), %r7, %r6
    pushl %r11
    pushl $0
    pushl $QIO_READLBN
    pushl $1
    pushl $READ_BYTES
    pushab stage2
    calls $6, (%r6)
    blbs %r0, loaded
    halt
loaded:
    brw stage2

.org 0x19e
    .byte 0x18, 0, 0, 0xe7, 0, 0, 0, 0
    .long BOOT_PAGES, 0, 0x200, BOOT_PAGES + 0x200

.org 0x200
stage2:
    /* This cookie resides on disk outside the VMB block and catches a bad load. */
    cmpl media_cookie, $0x4f444945
    bneq boot_bad
    movab msg_load, %r4
    bsbw say

    mfpr $PR_SID, %r0
    extzv $24, $8, %r0, %r0
    cmpl %r0, $1              /* VAX-11/780 family system type */
    bneq boot_bad
    movab msg_sid, %r4
    bsbw say

    /* MOVC3 exercises the native string engine, with an adjacent canary. */
    movl $0x91abcdef, canary
    movc3 $9, crc_input, scratch
    cmpl canary, $0x91abcdef
    bneq boot_bad
    cmpl scratch, $0x34333231
    bneq boot_bad
    cmpb scratch+8, $0x39
    bneq boot_bad
    movab msg_ram, %r4
    bsbw say

    /* DEC CRC returns the uncomplemented accumulator in r0. */
    crc crc_table, $-1, $9, scratch
    mcoml %r0, %r0
    cmpl %r0, crc_expected
    bneq crc_bad
    movab msg_crc, %r4
    bsbw say
    movab msg_ok, %r4
    bsbw say
    brb finish
boot_bad:
    movab msg_bad, %r4
    bsbw say
    brb finish
crc_bad:
    movab msg_bad_crc, %r4
    bsbw say
finish:
    bsbw tx_wait
    halt

say:
    movzbl (%r4)+, %r3
    beql say_done
    bsbw tx_wait
    mtpr %r3, $PR_TXDB
    brb say
say_done:
    rsb

tx_wait:
    movl $65535, %r2
1:
    mfpr $PR_TXCS, %r1
    bitl $TX_READY, %r1
    bneq 2f
    sobgtr %r2, 1b
    halt
2:
    rsb

.p2align 2
crc_expected:
    .long 0xcbf43926
crc_table:
    .long 0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac
    .long 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c
    .long 0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c
    .long 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c
crc_input:
    .ascii "123456789"
.p2align 2
scratch:
    .space 9
canary:
    .space 4

msg_load: .asciz "eidolon: VMB loaded RP06 stage two\r\n"
msg_sid: .asciz "eidolon: SID identifies VAX-11/780 family\r\n"
msg_ram: .asciz "eidolon: MOVC3 and RAM canary OK\r\n"
msg_crc: .asciz "eidolon: native CRC32 CBF43926 verified\r\n"
msg_ok: .asciz "eidolon: VAX-11/780 boot OK\r\n"
msg_bad: .asciz "eidolon: VAX seed self-test failed\r\n"
msg_bad_crc: .asciz "eidolon: native CRC32 self-test failed\r\n"

/* Last sector read, not merely an extension of the first. */
.org 0x1e00
media_cookie:
    .long 0x4f444945
