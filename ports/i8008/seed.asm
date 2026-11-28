; Eidolon / Intel 8008, loaded at the SCELBI simulator reset PC.
; Intentionally uses only native 8008 instructions and the hardware call stack.
.org 0x0000
entry:
    JMP start

start:
    LHLI banner
    CAL puts

    ; Save, write, and read back distinct bytes below and above 0x1000.
    ; Use the same low address byte to expose truncated/aliased addressing.
    LHLI 0x0200
    LBM
    LAI 0x5a
    LMA
    LHI 0x3e
    LCM
    LAI 0xa5
    LMA
    LAM
    CPI 0xa5
    JFZ ram_fail
    LHI 0x02
    LAM
    CPI 0x5a
    JFZ ram_fail
    CAL ram_restore
    LHLI ram_ok
    CAL puts

    ; FF+1 wraps with carry and zero. 7F+1 sets sign with no carry.
    LAI 0xff
    ADI 1
    JFC alu_fail
    JFZ alu_fail
    LAI 0x7f
    ADI 1
    JTC alu_fail
    JFS alu_fail
    JTP alu_fail
    CPI 0x80
    JFZ alu_fail
    LHLI alu_ok
    CAL puts

    ; Two nested CALLs must return the correct value and control flow.
    CAL outside
    CPI 0x5a
    JFZ call_fail
    LHLI call_ok
    CAL puts

    LHLI boot_ok
    CAL puts
    HLT

ram_fail:
    CAL ram_restore
    LHLI bad_ram
    JMP fail
alu_fail:
    LHLI bad_alu
    JMP fail
call_fail:
    LHLI bad_call
fail:
    CAL puts
    HLT

ram_restore:
    LHLI 0x3e00
    LMC
    LHI 0x02
    LMB
    RET

outside:
    CAL inside
    XRI 0xa5
    RET
inside:
    LAI 0xff
    RET

puts:
    LAM
    CPI 0
    RTZ
    CAL putc
    INL
    JFZ puts
    ICH
    JMP puts

; SCELBI serial bit output at instruction port index 14 (octal 16,
; also called output port 6). LSB first, one OUT per bit. Simulator
; models framing, not physical serial timing; no cycle delays here.
putc:
    LEA
    LAI 0
    OUT 14
    LDI 8
bits:
    LAE
    OUT 14
    RRC
    LEA
    DCD
    JFZ bits
    LAI 1
    OUT 14
    RET

banner:
    .asciz "EIDOLON / INTEL 8008\r\n"
ram_ok:
    .asciz "16K RAM HIGH/LOW PASS\r\n"
alu_ok:
    .asciz "ALU FLAGS PASS\r\n"
call_ok:
    .asciz "NESTED CALL/RET PASS\r\n"
boot_ok:
    .asciz "EIDOLON 8008 BOOT OK\r\n"
bad_ram:
    .asciz "EIDOLON 8008 RAM FAIL\r\n"
bad_alu:
    .asciz "EIDOLON 8008 ALU FAIL\r\n"
bad_call:
    .asciz "EIDOLON 8008 CALL FAIL\r\n"
