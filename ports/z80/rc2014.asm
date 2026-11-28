; Eidolon Z80 seed for an RC2014 Classic II with the MC68B50 serial board.
; Cold reset enters the ROM at address zero. No existing monitor is needed.
ACIA_STATUS: equ 0x80
ACIA_DATA:   equ 0x81
WORK:        equ 0x8000

org 0x0000

reset:
    di
    ld sp,0x0000       ; first push uses the top two bytes of RAM
    ld a,0x03         ; ACIA master reset
    out (ACIA_STATUS),a
    ld a,0x16         ; divide by 64, 8 data bits, no parity, one stop bit
    out (ACIA_STATUS),a
    ld hl,banner
    call puts

run_checks:
    ld hl,vector
    ld de,WORK
    ld bc,vector_end-vector
    ldir
    ld hl,WORK
    ld de,vector
    ld b,vector_end-vector
check_copy:
    ld a,(de)
    cp (hl)
    jr nz,ram_fail
    inc de
    inc hl
    djnz check_copy

    ld ix,WORK
    ld (ix+12),0xa5
    ld a,(ix+12)
    cp 0xa5
    jr nz,ram_fail
    ld (ix+12),0x5a
    ld a,(ix+12)
    cp 0x5a
    jr nz,ram_fail
    ld hl,ram_ok
    call puts

    ld hl,WORK
    ld bc,vector_end-vector
    call crc16
    ld hl,(crc_oracle)
    or a
    sbc hl,de
    jr nz,crc_fail
    ld hl,crc_ok
    call puts
    ld hl,ready
    call puts

monitor:
    in a,(ACIA_STATUS)
    bit 0,a
    jr z,monitor
    in a,(ACIA_DATA)
    cp '?'
    jr z,help
    cp 'T'
    jr z,run_checks
    cp 't'
    jr z,run_checks
    jr monitor

help:
    ld hl,help_text
    call puts
    jr monitor

ram_fail:
    ld hl,ram_bad
    jr fail
crc_fail:
    ld hl,crc_bad
fail:
    call puts
stop:
    halt
    jr stop

; Output one NUL-terminated string. Each character waits for ACIA TDRE.
puts:
    ld a,(hl)
    or a
    ret z
tx_wait:
    in a,(ACIA_STATUS)
    bit 1,a
    jr z,tx_wait
    ld a,(hl)
    out (ACIA_DATA),a
    inc hl
    jr puts

; CRC-16/CCITT-FALSE: initial 0xffff, polynomial 0x1021, non-reflected.
; Input HL = byte pointer, BC = nonzero byte count. Result DE.
crc16:
    ld de,0xffff
crc_byte:
    ld a,(hl)
    inc hl
    xor d
    ld d,a
    push bc
    ld b,8
crc_bit:
    sla e
    rl d
    jr nc,crc_next
    ld a,e
    xor 0x21
    ld e,a
    ld a,d
    xor 0x10
    ld d,a
crc_next:
    djnz crc_bit
    pop bc
    dec bc
    ld a,b
    or c
    jr nz,crc_byte
    ret

banner:    db "eidolon: Z80 reset / RC2014",13,10,0
ram_ok:    db "eidolon: SRAM and Z80 LDIR/IX OK",13,10,0
crc_ok:    db "eidolon: CRC-16/CCITT-FALSE 29B1 OK",13,10,0
ready:     db "eidolon: Z80 boot OK",13,10,0
help_text: db "eidolon: ? help, T retest SRAM and CRC",13,10,0
ram_bad:   db "eidolon: SRAM self-test FAILED",13,10,0
crc_bad:   db "eidolon: CRC-16 self-test FAILED",13,10,0
vector:    db "123456789"
vector_end:
crc_oracle: dw 0x29b1

defs 0x2000-$,0xff
