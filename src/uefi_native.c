#include "uefi_probe.h"
#include "probe_shell.h"
#ifndef EIDOLON_PROBE_HOST_IO
#include "x86_io.h"
#endif
static const struct {char c; uint8_t pattern[7];} glyphs[] = {
    {'E',{31,16,16,30,16,16,31}}, {'I',{31,4,4,4,4,4,31}},
    {'D',{30,17,17,17,17,17,30}}, {'O',{14,17,17,17,17,17,14}},
    {'L',{16,16,16,16,16,16,31}}, {'N',{17,25,25,21,19,19,17}},
    {'A',{14,17,17,31,17,17,17}}, {'T',{31,4,4,4,4,4,4}},
    {'V',{17,17,17,17,17,10,4}}, {'K',{17,18,20,24,20,18,17}},
    {'C',{14,17,16,16,16,17,14}}, {'R',{30,17,17,30,20,18,17}},
    {'F',{31,16,16,30,16,16,16}}, {'M',{17,27,21,21,17,17,17}},
    {'Y',{17,17,10,4,4,4,4}}, {'H',{17,17,17,31,17,17,17}},
    {'U',{17,17,17,17,17,17,14}}, {'S',{15,16,16,14,1,1,30}},
    {'W',{17,17,17,21,21,21,10}}, {'P',{30,17,17,30,16,16,16}},
    {'G',{14,17,16,23,17,17,15}}, {'B',{30,17,17,30,17,17,30}},
    {'J',{7,2,2,2,2,18,12}}, {'Q',{14,17,17,17,21,18,13}},
    {'X',{17,17,10,4,10,17,17}}, {'Z',{31,1,2,4,8,16,31}},
    {'>',{16,8,4,2,4,8,16}},

};

static void rect(const probe_native_state *s, unsigned x, unsigned y,
                 unsigned w, unsigned h, uint32_t px) {
    if (x>=s->width || y>=s->height || w>s->width-x || h>s->height-y) return;
    for (unsigned j=y; j<y+h; ++j)
        for (unsigned i=x; i<x+w; ++i) s->pixels[(size_t)j*s->stride+i]=px;
}
static void label(const probe_native_state *s, unsigned x, unsigned y, const char *p) {
    for (; *p; ++p,x+=12) {
        for (unsigned i=0; i<sizeof(glyphs)/sizeof(glyphs[0]); ++i) {
            if (glyphs[i].c!=*p) continue;
            for (unsigned j=0; j<7; ++j)
                for (unsigned k=0; k<5; ++k)
                    if (glyphs[i].pattern[j]&(16u>>k)) rect(s,x+2*k,y+2*j,2,2,0x00f4f4f4);
            break;
        }
    }
}
static _Noreturn void park(void) {
#ifdef EIDOLON_PROBE_HOST_IO
    probe_host_park();
#else
    for (;;) __asm__ volatile("cli; hlt");
#endif
}

/* Firmware advertises the controller, but may not have left the first
 * port enabled and translated. Inspect its config, never reconfigure it.
 * All controller waits are bounded; no controller access on absent ACPI bit. */
static int ready_8042(void) {
    unsigned drained=0;
    unsigned idle=0;
    for (unsigned i=0; i<10000; ++i) {
        const uint8_t v=x86_in8(0x64);
        if (v==0xff) return 0;
        if (v&1) {
            if (++drained>64) return 0;
            (void)x86_in8(0x60);
            continue;
        }
        if (!(v&2)) { idle=1; break; }
        __asm__ volatile("pause");
    }
    if (!idle) return 0;
    x86_out8(0x64,0x20); /* read controller configuration byte */
    for (unsigned i=0; i<10000; ++i) {
        const uint8_t v=x86_in8(0x64);
        if (v==0xff) return 0;
        if (v&1) {
            const uint8_t c=x86_in8(0x60);
            if (v&0xe0) continue; /* AUX, timeout or parity */
            return (c&0xd8)==0x40;
        }
        __asm__ volatile("pause");
    }
    return 0;
}

static const char *storage(const probe_native_state *s) {
    return s->checksum_ok ? "STORAGE CHECK OK" : "STORAGE UNVERIFIED";
}

static void draw_prompt(const probe_native_state *s, const probe_shell *sh) {
    rect(s,16,106,252,14,0x00151515);
    label(s,16,106,">");
    label(s,28,106,sh->line);
}
static void draw_result(const probe_native_state *s, const char *result) {
    rect(s,16,132,264,14,0x00151515);
    label(s,16,132,result);
}

_Noreturn void probe_native_main(const probe_native_state *s) {
    rect(s,0,0,s->width,s->height,0x00151515);
    rect(s,16,16,248,4,0x00bcbcbc);
    label(s,16,30,"EIDOLON NATIVE OK");
    label(s,16,56,storage(s));
    label(s,16,82,"RESET TO RETURN");
    if (!s->ps2_advertised || !ready_8042()) {
        draw_result(s,"NO PS INPUT");
        park();
    }
    probe_shell sh = {0};
    draw_prompt(s,&sh);
    draw_result(s,"INPUT READY");
    for (;;) {
        const uint8_t v=x86_in8(0x64);
        if (v==0xff || !(v&1)) { __asm__ volatile("pause"); continue; }
        const uint8_t key=x86_in8(0x60);
        if (v&0xe0) { sh.extended=0; continue; }
        const probe_action a=probe_shell_feed(&sh,key);
        switch (a) {
        case PS_NONE: continue;
        case PS_HELP: draw_result(s,"FACTS CHECK CLEAR PARK"); break;
        case PS_FACTS:
            draw_result(s,s->sha_binding==2 ? "SHA HARDWARE VERIFIED" :
                          s->sha_binding==1 ? "SHA SCALAR VERIFIED" : "SHA NOT VERIFIED");
            break;
        case PS_CHECK: draw_result(s,storage(s)); break;
        case PS_CLEAR: draw_result(s,""); break;
        case PS_PARK: draw_result(s,"PARKED"); park();
        case PS_UNKNOWN: draw_result(s,"UNKNOWN COMMAND"); break;
        case PS_TOO_LONG: draw_result(s,"COMMAND TOO LONG"); break;
        case PS_PROMPT: case PS_EDIT: break;
        }
        draw_prompt(s,&sh);
    }
}
