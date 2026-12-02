#include "keyboard.h"

/* Set 1 make codes 0x00..0x58: unshifted and shifted characters as code
 * points; 0 means "no character". US layout; the UK overrides follow. */
static const uint8_t base_us[0x59]={
    0,27,'1','2','3','4','5','6','7','8','9','0','-','=',127,'\t',
    'q','w','e','r','t','y','u','i','o','p','[',']','\r',0,'a','s',
    'd','f','g','h','j','k','l',';','\'','`',0,'\\','z','x','c','v',
    'b','n','m',',','.','/',0,'*',0,' ',0,0,0,0,0,0,
    0,0,0,0,0,0,0,'7','8','9','-','4','5','6','+','1',
    '2','3','0','.',0,0,'\\',0,0,
};
static const uint8_t shift_us[0x59]={
    0,27,'!','@','#','$','%','^','&','*','(',')','_','+',127,'\t',
    'Q','W','E','R','T','Y','U','I','O','P','{','}','\r',0,'A','S',
    'D','F','G','H','J','K','L',':','"','~',0,'|','Z','X','C','V',
    'B','N','M','<','>','?',0,'*',0,' ',0,0,0,0,0,0,
    0,0,0,0,0,0,0,'7','8','9','-','4','5','6','+','1',
    '2','3','0','.',0,0,'|',0,0,
};
typedef struct { uint8_t code; uint16_t plain, shifted, altgr; } override;
static const override uk[]={
    {0x02,'1','!',0},       {0x03,'2','"',0},      {0x04,'3',0xa3,0},
    {0x05,'4','$',0x20ac},  {0x28,'\'','@',0},     {0x29,'`',0xac,0xa6},
    {0x2b,'#','~',0},       {0x56,'\\','|',0},
};

void kbd_init(kbd *k,unsigned layout) {
    *k=(kbd){0};
    k->layout=layout==KBD_UK?KBD_UK:KBD_US;
}

const char *kbd_layout_name(unsigned layout) { return layout==KBD_UK?"uk":"us"; }

static unsigned utf8(uint32_t cp,uint8_t *out) {
    if(cp<0x80) { out[0]=(uint8_t)cp; return 1; }
    if(cp<0x800) {
        out[0]=(uint8_t)(0xc0|(cp>>6)); out[1]=(uint8_t)(0x80|(cp&0x3f));
        return 2;
    }
    out[0]=(uint8_t)(0xe0|(cp>>12)); out[1]=(uint8_t)(0x80|((cp>>6)&0x3f));
    out[2]=(uint8_t)(0x80|(cp&0x3f));
    return 3;
}

static unsigned sequence(const char *s,uint8_t *out) {
    unsigned n=0;
    while(s[n] && n<KBD_OUT) { out[n]=(uint8_t)s[n]; ++n; }
    return n;
}

static unsigned extended(kbd *k,unsigned code,unsigned release,uint8_t *out) {
    switch(code) {
    case 0x1d: k->ctrl_r=!release; return 0;
    case 0x38:
        if(k->layout==KBD_UK) k->altgr=!release;
        else k->alt_r=!release; /* US: right Alt is Alt, tracked separately */
        return 0;
    case 0x2a: case 0x36: return 0; /* fake shifts around navigation keys */
    }
    if(release) return 0;
    switch(code) {
    case 0x1c: return sequence("\r",out);
    case 0x35: return sequence("/",out);
    case 0x47: return sequence("\033[H",out);
    case 0x48: return sequence("\033[A",out);
    case 0x49: return sequence("\033[5~",out);
    case 0x4b: return sequence("\033[D",out);
    case 0x4d: return sequence("\033[C",out);
    case 0x4f: return sequence("\033[F",out);
    case 0x50: return sequence("\033[B",out);
    case 0x51: return sequence("\033[6~",out);
    case 0x52: return sequence("\033[2~",out);
    case 0x53: return sequence("\033[3~",out);
    default: return 0;
    }
}

unsigned kbd_feed(kbd *k,uint8_t byte,uint8_t out[KBD_OUT]) {
    if(k->skip) { --k->skip; return 0; }
    if(byte==0xe0) { k->prefix=0xe0; return 0; }
    if(byte==0xe1) { k->skip=5; k->prefix=0; return 0; } /* Pause */
    const unsigned release=byte&0x80, code=byte&0x7fu;
    if(k->prefix==0xe0) { k->prefix=0; return extended(k,code,release,out); }
    switch(code) {
    case 0x2a: k->shift_l=!release; return 0;
    case 0x36: k->shift_r=!release; return 0;
    case 0x1d: k->ctrl_l=!release; return 0;
    case 0x38: k->alt_l=!release; return 0;
    case 0x3a: if(!release) k->caps^=1; return 0;
    }
    if(release || code>=0x59) return 0;
    const unsigned shift=k->shift_l||k->shift_r;
    uint32_t cp=shift?shift_us[code]:base_us[code];
    const unsigned letter=base_us[code]>='a' && base_us[code]<='z';
    if(letter && k->caps) cp=shift?base_us[code]:shift_us[code];
    if(k->layout==KBD_UK) {
        for(unsigned i=0;i<sizeof(uk)/sizeof(uk[0]);i++) {
            if(uk[i].code!=code) continue;
            cp=k->altgr?uk[i].altgr:shift?uk[i].shifted:uk[i].plain;
            break;
        }
        if(k->altgr && cp>0x7f && cp!=0) return utf8(cp,out);
        if(k->altgr) return 0; /* no third level on this key */
    }
    if(!cp) return 0;
    unsigned n=0;
    if(k->alt_l || k->alt_r) out[n++]=27;
    if((k->ctrl_l||k->ctrl_r)) {
        if(letter) cp=base_us[code]&0x1fu;
        else if(cp=='[') cp=27;
        else if(cp==' ' || cp=='@' || cp=='2') cp=0;
        else if(cp=='\\') cp=28;
        else if(cp==']') cp=29;
        else if(cp=='-' || cp=='_') cp=31;
    }
    return n+utf8(cp,out+n);
}
