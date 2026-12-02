/* Host checks for the framebuffer console's terminal model. */
#include "../src/fb_console.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static fbc t;

static void fail(const char *what) { fprintf(stderr,"check_fb_console: %s\n",what); exit(1); }
static void feed(const char *s) { while(*s) fbc_feed(&t,(uint8_t)*s++); }
static unsigned at(unsigned r,unsigned c) { return t.cells[r][c]; }
static void row_is(unsigned r,const char *s) {
    for(unsigned c=0;c<t.cols;c++) {
        unsigned want=c<strlen(s)?fbc_glyph((uint8_t)s[c]):0;
        if((at(r,c)&~(unsigned)FBC_REVERSE)!=want) {
            fprintf(stderr,"row %u col %u: %x != %x (%s)\n",r,c,at(r,c),want,s);
            exit(1);
        }
    }
}

int main(void) {
    fbc_init(&t,10,3);
    feed("ab\r\ncd");
    row_is(0,"ab"); row_is(1,"cd");
    if(t.row!=1 || t.col!=2) fail("cursor after text");
    /* Wrap and scroll. */
    feed("\r\n0123456789X");
    row_is(0,"cd"); row_is(1,"0123456789"); row_is(2,"X");
    feed("\r\nY");
    row_is(0,"0123456789"); row_is(1,"X"); row_is(2,"Y");
    /* Backspace and erase to end of line, as the line editor redraws. */
    fbc_init(&t,20,4);
    feed("> \033[shello\033[u\033[Jhi");
    row_is(0,"> hi");
    feed("x\b\033[K");
    row_is(0,"> hi");
    /* Saved cursor follows a scroll. */
    fbc_init(&t,8,2);
    feed("\r\n\033[sab\r\ncd");
    if(t.saved_row!=0) fail("saved row did not follow scroll");
    feed("\033[u\033[J");
    row_is(0,""); row_is(1,"");
    /* Reverse video. */
    fbc_init(&t,8,2);
    feed("a\033[7mb\033[0mc\033[7md\033[27me");
    if(at(0,0)&FBC_REVERSE || !(at(0,1)&FBC_REVERSE) || at(0,2)&FBC_REVERSE ||
       !(at(0,3)&FBC_REVERSE) || at(0,4)&FBC_REVERSE) fail("reverse video");
    /* UTF-8: pound sign, a CJK placeholder, a malformed byte, truncation. */
    fbc_init(&t,8,2);
    feed("\xc2\xa3\xe4\xb8\xad\xff\xc2Z");
    if(at(0,0)!=fbc_glyph(0xa3)) fail("pound sign");
    if(at(0,1)!=FBC_PLACEHOLDER || at(0,2)!=FBC_PLACEHOLDER ||
       at(0,3)!=FBC_PLACEHOLDER || at(0,4)!=fbc_glyph('Z')) fail("placeholders");
    /* Tab, clear screen, cursor addressing, unknown sequences, BEL. */
    fbc_init(&t,20,3);
    feed("a\tb\a\033[?25l\033]x");
    if(at(0,8)!=fbc_glyph('b')) fail("tab");
    if(at(0,9)!=fbc_glyph('x')) fail("unknown ESC"); /* ESC ] consumed */
    feed("\033[2;5Hq\033[2J");
    for(unsigned r=0;r<3;r++) row_is(r,"");
    feed("\033[3;1Hz\033[Aw");
    if(at(2,0)!=fbc_glyph('z') || at(1,1)!=fbc_glyph('w')) fail("cursor movement");
    /* Bounds: huge parameters clamp, never index outside. */
    feed("\033[999;999Hm\033[99999999Cn\033[999D\033[999B");
    if(t.row!=2 || t.col!=0) fail("clamping");
    fbc_init(&t,100000,100000);
    if(t.cols!=FBC_MAX_COLS || t.rows!=FBC_MAX_ROWS) fail("size clamp");
    for(unsigned i=0;i<100000;i++) fbc_feed(&t,(uint8_t)(i*2654435761u>>13));
    puts("check_fb_console: terminal model PASS");
    return 0;
}
