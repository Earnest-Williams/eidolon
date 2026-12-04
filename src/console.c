#include "console.h"
#include "console_font.h"
#include "display.h"
#include "fb_console.h"
#include "keyboard.h"
#include "x86_io.h"
#include "i8042.h"
#include "usb_keyboard.h"

static console_status status;
static eidolon_display screen;
static fbc term;
static kbd keys, usb_keys;
static usb_boot_keys usb_report;
enum { TEXT_QUEUE=64, EVENT_QUEUE=64 };
static uint8_t text[TEXT_QUEUE];
static unsigned text_head, text_n;
static kbd_event events[EVENT_QUEUE];
static unsigned event_head, event_n, capture;
static unsigned cursor_col, cursor_row, painted;
static uint32_t fg, bg;

void console_init(const eidolon_handoff *h) {
    status=(console_status){0};
    kbd_init(&keys,KBD_US); kbd_init(&usb_keys,KBD_US);
    status.keyboard=h->ps2_8042<0?CK_NOT_PROBED:!h->ps2_8042?CK_NOT_ADVERTISED:
                    i8042_ready_config(&status.keyboard_config)?CK_READY:CK_REFUSED;
    status.keyboard_irq=status.keyboard==CK_READY && (status.keyboard_config&1);
    const eidolon_display *d=&h->display;
    status.display=CD_NONE;
    if(!d->bytes) return;
    status.display=CD_REFUSED;
    status.width=d->width; status.height=d->height;
    if(d->format>1 || (d->base&3) || d->width<CONSOLE_FONT_W || d->height<CONSOLE_FONT_H ||
       !fb_disjoint_from_ram(h)) return;
    /* Prove a mapping can be made (address width, PAT) before using it. */
    fb_map m;
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0; cli":"=r"(flags)::"memory");
    const int ok=fb_map_start(&m,d,&status.cache);
    if(ok) fb_map_end(&m);
    if(flags&0x200) __asm__ volatile("sti":::"memory");
    if(!ok) return;
    screen=*d;
    status.cols=d->width/CONSOLE_FONT_W;
    status.rows=d->height/CONSOLE_FONT_H;
    if(status.cols>FBC_MAX_COLS) status.cols=FBC_MAX_COLS;
    if(status.rows>FBC_MAX_ROWS) status.rows=FBC_MAX_ROWS;
    fbc_init(&term,status.cols,status.rows);
    fg=fb_pixel(d->format,0xd0d4d8);
    bg=fb_pixel(d->format,0x101418);
    painted=0;
    status.display=CD_READY;
}

const console_status *console_state(void) { return &status; }

void console_feed(uint8_t b) {
    if(status.display==CD_READY) fbc_feed(&term,b);
}

static inline void put(fb_map *m,uint64_t at,uint32_t c) {
    *(volatile uint32_t *)fb_map_pixel(m,&screen,at)=c;
}

static void draw_cell(fb_map *m,unsigned row,unsigned col,unsigned cell,int cursor) {
    const unsigned glyph=cell&~(unsigned)FBC_REVERSE;
    const int reverse=!!(cell&FBC_REVERSE)^cursor;
    const uint32_t on=reverse?bg:fg, off=reverse?fg:bg;
    for(unsigned y=0;y<CONSOLE_FONT_H;y++) {
        unsigned bits;
        if(glyph<FBC_PLACEHOLDER) bits=console_font[glyph][y];
        else bits=y==1 || y==CONSOLE_FONT_H-2?0x7e:y>1 && y<CONSOLE_FONT_H-2?0x42:0;
        const uint64_t line=screen.base+
            ((uint64_t)(row*CONSOLE_FONT_H+y)*screen.stride+(uint64_t)col*CONSOLE_FONT_W)*4;
        for(unsigned x=0;x<CONSOLE_FONT_W;x++) put(m,line+x*4u,bits&(0x80u>>x)?on:off);
    }
}

void console_flush(void) {
    if(status.display!=CD_READY) return;
    const unsigned col=term.col<term.cols?term.col:term.cols-1;
    if(painted && !term.all_dirty && col==cursor_col && term.row==cursor_row) {
        unsigned any=0;
        for(unsigned r=0;r<term.rows;r++) any|=term.dirty[r];
        if(!any) return;
    }
    fb_map m;
    unsigned cache;
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0; cli":"=r"(flags)::"memory");
    if(!fb_map_start(&m,&screen,&cache)) {
        if(flags&0x200) __asm__ volatile("sti":::"memory");
        status.display=CD_REFUSED;
        return;
    }
    if(!painted) {
        /* Clear the margins the cell grid does not cover. */
        for(uint32_t y=0;y<screen.height;y++)
            for(uint32_t x=y<term.rows*CONSOLE_FONT_H?term.cols*CONSOLE_FONT_W:0;x<screen.width;x++)
                put(&m,screen.base+((uint64_t)y*screen.stride+x)*4,bg);
        term.all_dirty=1;
    }
    if(cursor_row<term.rows) term.dirty[cursor_row]=1;
    term.dirty[term.row]=1;
    for(unsigned r=0;r<term.rows;r++) {
        if(!term.all_dirty && !term.dirty[r]) continue;
        for(unsigned c=0;c<term.cols;c++)
            draw_cell(&m,r,c,term.cells[r][c],r==term.row && c==col);
        term.dirty[r]=0;
    }
    term.all_dirty=0;
    cursor_col=col; cursor_row=term.row; painted=1;
    fb_map_end(&m);
    if(flags&0x200) __asm__ volatile("sti":::"memory");
}

static void enqueue(kbd *decoder,uint8_t code) {
    uint8_t out[KBD_OUT];
    const unsigned n=kbd_feed(decoder,code,out);
    if(capture) {
        /* A full queue drops the newest event, never kernel memory. */
        if(decoder->has_event && event_n<EVENT_QUEUE)
            events[(event_head+event_n++)%EVENT_QUEUE]=decoder->event;
    } else if(text_n+n<=TEXT_QUEUE) {
        for(unsigned i=0;i<n;i++) text[(text_head+text_n++)%TEXT_QUEUE]=out[i];
    }
}
static void usb_enqueue(void *ctx,uint16_t key,int down) {
    kbd *decoder=ctx;
    if(key&0x100u) enqueue(decoder,0xe0);
    enqueue(decoder,(key&0x7fu)|(down?0:0x80));
}
unsigned console_usb_init(int (*outside_ram)(uint64_t,uint64_t)) {
    return usb_keyboard_init(outside_ram);
}
int console_usb_keyboard(void) { return usb_keyboard_active(); }
int console_keyboard_ready(void) { return status.keyboard==CK_READY || console_usb_keyboard(); }

void console_service(void) {
    /* PS/2 and USB track physical modifiers separately, but share layout
       and the consumer queues. Never let one source consume the other. */
    if(status.keyboard==CK_READY)
        for(unsigned reads=0;reads<32;reads++) {
            const uint8_t v=x86_in8(0x64);
            if(v==0xff || !(v&1)) break;
            const uint8_t code=x86_in8(0x60);
            if(!(v&0xe0)) enqueue(&keys,code); /* AUX, timeout or parity */
        }
    /* Take queued reports only while the consumer queues can hold all one
       report may produce (six new keys of text, or twenty transitions);
       the rest stay queued in the controller. */
    while(text_n+6*KBD_OUT<=TEXT_QUEUE && event_n+20<=EVENT_QUEUE) {
        uint8_t report[USB_BOOT_REPORT]={0};
        const int rc=usb_keyboard_poll(report);
        if(!rc) break;
        (void)usb_boot_update(&usb_report,report,usb_enqueue,&usb_keys);
        if(rc<0) break;
    }
}

int console_key(void) {
    if(!text_n) console_service();
    if(!text_n) return -1;
    const uint8_t b=text[text_head];
    text_head=(text_head+1)%TEXT_QUEUE; --text_n;
    return b;
}

int console_input_pending(void) {
    if(text_n) return 1;
    if(status.keyboard!=CK_READY) return 0;
    const uint8_t v=x86_in8(0x64);
    return v!=0xff && (v&1);
}

void console_capture(int on) {
    capture=!!on;
    event_n=event_head=0;
}
int console_captured(void) { return (int)capture; }
int console_event(kbd_event *out) {
    if(!event_n) console_service();
    if(!event_n) return 0;
    *out=events[event_head];
    event_head=(event_head+1)%EVENT_QUEUE; --event_n;
    return 1;
}

static void select_layout(kbd *decoder,unsigned layout) {
    const unsigned right_alt=decoder->alt_r || decoder->altgr;
    decoder->layout=layout==KBD_UK?KBD_UK:KBD_US;
    decoder->alt_r=right_alt && decoder->layout==KBD_US;
    decoder->altgr=right_alt && decoder->layout==KBD_UK;
}
void console_set_layout(unsigned layout) {
    select_layout(&keys,layout); select_layout(&usb_keys,layout);
}
unsigned console_layout(void) { return keys.layout; }
