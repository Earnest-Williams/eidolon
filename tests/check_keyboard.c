/* Host checks for the PS/2 set 1 keyboard decoder. */
#include "../src/keyboard.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static kbd k;
static char got[256];
static unsigned used;

static void keys(const uint8_t *codes,unsigned n) {
    used=0;
    for(unsigned i=0;i<n;i++) {
        uint8_t out[KBD_OUT];
        unsigned m=kbd_feed(&k,codes[i],out);
        if(m>KBD_OUT || used+m>=sizeof(got)) { fputs("overflow\n",stderr); exit(1); }
        memcpy(got+used,out,m); used+=m;
    }
    got[used]=0;
}
#define KEYS(...) do { static const uint8_t c_[]={__VA_ARGS__}; keys(c_,sizeof(c_)); } while(0)
static void expect(const char *want,const char *what) {
    if(used!=strlen(want) || memcmp(got,want,used)) {
        fprintf(stderr,"check_keyboard: %s: got",what);
        for(unsigned i=0;i<used;i++) fprintf(stderr," %02x",(uint8_t)got[i]);
        fputc('\n',stderr);
        exit(1);
    }
}

int main(void) {
    kbd_init(&k,KBD_US);
    KEYS(0x23,0xa3,0x17,0x97,0x39,0xb9,0x1c,0x9c); expect("hi \r","plain");
    KEYS(0x2a,0x23,0xa3,0xaa,0x17,0x97); expect("Hi","left shift");
    KEYS(0x36,0x03,0x83,0xb6,0x03,0x83); expect("@2","right shift digit");
    KEYS(0x3a,0xba,0x1e,0x9e,0x2a,0x1e,0x9e,0x02,0x82,0xaa,0x3a,0xba); expect("Aa!","caps lock");
    if(k.caps) { fputs("caps stuck\n",stderr); return 1; }
    KEYS(0x1d,0x2e,0xae,0x9d,0x2e); expect("\003c","ctrl-c");
    KEYS(0xe0,0x1d,0x16,0x96,0xe0,0x9d); expect("\025","right ctrl-u");
    KEYS(0x1d,0x07,0x87,0x35,0xb5,0xe0,0x35,0xe0,0xb5,0x2a,0x07,0x87,0x35,0xb5,0xaa,0x9d);
    expect("\036\037\037\036\037","ctrl-6, ctrl-/, ctrl-keypad divide, ctrl-^, ctrl-?");
    KEYS(0x1d,0x02,0x82,0x0d,0x8d,0x38,0x27,0xa7,0xb8,0x9d,0x0d,0x8d);
    expect("=","unmapped ctrl chord sends neither text nor an alt prefix");
    KEYS(0x1d,0x0e,0x8e,0x0f,0x8f,0x1c,0x9c,0x01,0x81,0x9d);
    expect("\177\t\r\033","ctrl preserves already non-printable keys");
    KEYS(0x38,0x30,0xb0,0xb8); expect("\033b","alt-b");
    KEYS(0x0e,0x8e,0x0f,0x01); expect("\177\t\033","bs tab esc");
    KEYS(0xe0,0x48,0xe0,0xc8,0xe0,0x50,0xe0,0x4d,0xe0,0x4b,0xe0,0x53,0xe0,0x49);
    expect("\033[A\033[B\033[C\033[D\033[3~\033[5~","navigation");
    KEYS(0xe0,0x2a,0xe0,0x47,0xe0,0xc7,0xe0,0xaa); expect("\033[H","fake shift");
    KEYS(0xe0,0x1c,0xe0,0x35,0x4f,0x37,0x4e); expect("\r/1*+","keypad");
    KEYS(0xe1,0x1d,0x45,0xe1,0x9d,0xc5,0x1e); expect("a","pause skipped");
    KEYS(0x3b,0x57,0x45,0x46,0x56); expect("\\","function keys silent, ISO key");
    KEYS(0x2a,0x28,0x29,0x2b,0xaa); expect("\"~|","us punctuation");
    KEYS(0xe0,0x38,0x05,0xe0,0xb8); expect("\0334","us right alt is alt");
    /* Each Alt is its own key: releasing left Alt while right Alt is held
       keeps Alt down. */
    KEYS(0x38,0xe0,0x38,0xb8,0x30,0xe0,0xb8,0x30); expect("\033bb","alt keys tracked separately");

    kbd_init(&k,KBD_UK);
    KEYS(0x2a,0x04,0x03,0x28,0x2b,0x56,0x29,0xaa); expect("\xc2\xa3\"@~|\xc2\xac","uk shifted");
    KEYS(0x28,0x2b,0x56,0x29,0x03); expect("'#\\`2","uk plain");
    KEYS(0xe0,0x38,0x05,0x29,0x1e,0xe0,0xb8,0x1e); expect("\xe2\x82\xac\xc2\xa6" "a","uk altgr");
    if(strcmp(kbd_layout_name(KBD_UK),"uk") || strcmp(kbd_layout_name(7),"us")) return 1;

    /* Key events: make and break, extended keys, modifiers, text. */
    kbd_init(&k,KBD_UK);
    uint8_t out[KBD_OUT];
    kbd_feed(&k,0x2a,out);
    if(!k.has_event || k.event.key!=0x2a || !k.event.down || strcmp(kbd_key_name(0x2a),"shift")) return 1;
    kbd_feed(&k,0x04,out);
    if(k.event.key!=0x04 || !(k.event.mods&KBD_SHIFT) || k.event.text_len!=2 ||
       memcmp(k.event.text,"\xc2\xa3",2) || strcmp(kbd_key_name(0x04),"3")) return 1;
    kbd_feed(&k,0x84,out);
    if(k.event.down || k.event.text_len) return 1;
    kbd_feed(&k,0xaa,out);
    kbd_feed(&k,0xe0,out);
    if(k.has_event) return 1;
    kbd_feed(&k,0x48,out);
    if(k.event.key!=0x148 || !k.event.down || k.event.text_len || strcmp(kbd_key_name(0x148),"up")) return 1;
    kbd_feed(&k,0xe0,out); kbd_feed(&k,0xaa,out);
    if(k.has_event) return 1; /* fake shift */
    kbd_feed(&k,0x1d,out); kbd_feed(&k,0x2e,out);
    if(!(k.event.mods&KBD_CTRL) || k.event.text_len) return 1; /* control byte is not text */
    if(kbd_feed(&k,0x35,out)!=1 || out[0]!=0x1f || k.event.text_len) return 1;
    if(kbd_feed(&k,0x03,out)!=1 || out[0]!=0 || k.event.text_len) return 1; /* Ctrl+2 is NUL */
    if(kbd_feed(&k,0x02,out)!=0 || !k.has_event || k.event.key!=0x02 ||
       !k.event.down || !(k.event.mods&KBD_CTRL) || k.event.text_len) return 1;
    kbd_feed(&k,0x2a,out);
    if(kbd_feed(&k,0x04,out)!=0 || k.event.text_len) return 1; /* no Ctrl+UK pound text */
    kbd_feed(&k,0xaa,out);
    kbd_feed(&k,0xe0,out); kbd_feed(&k,0x38,out);
    if(kbd_feed(&k,0x05,out)!=0 || k.event.text_len ||
       !(k.event.mods&KBD_CTRL) || !(k.event.mods&KBD_ALTGR)) return 1;
    kbd_feed(&k,0xe0,out); kbd_feed(&k,0xb8,out);
    kbd_feed(&k,0x9d,out);
    kbd_feed(&k,0x38,out); kbd_feed(&k,0x30,out);
    if(k.event.text_len!=1 || k.event.text[0]!='b' || !(k.event.mods&KBD_ALT)) return 1;
    kbd_feed(&k,0xb8,out);
    kbd_feed(&k,0x3b,out);
    if(k.event.key!=0x3b || k.event.text_len || strcmp(kbd_key_name(0x3b),"f1")) return 1;
    if(strcmp(kbd_key_name(0x1e),"a") || strcmp(kbd_key_name(0x1ff),"unknown") ||
       strcmp(kbd_key_name(0x5a),"unknown") || strcmp(kbd_key_name(0x0e),"backspace")) return 1;
    kbd_feed(&k,0xe1,out);
    for(unsigned i=0;i<5;i++) { kbd_feed(&k,(uint8_t)(0x1d+i),out); if(k.has_event) return 1; }
    puts("check_keyboard: key events with modifiers, text and names PASS");

    /* Every byte sequence is safe and bounded. */
    kbd_init(&k,KBD_UK);
    for(unsigned i=0;i<200000;i++) {
        uint8_t out[KBD_OUT];
        if(kbd_feed(&k,(uint8_t)(i*2654435761u>>11),out)>KBD_OUT) return 1;
    }
    puts("check_keyboard: set 1 decoding, US and UK layouts PASS");
    return 0;
}
