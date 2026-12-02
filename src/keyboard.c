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

static unsigned ctrl_down(const kbd *k) { return k->ctrl_l||k->ctrl_r; }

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
    case 0x35: out[0]=ctrl_down(k)?0x1f:'/'; return 1;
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

static unsigned mods(const kbd *k) {
    return ((k->shift_l||k->shift_r)?KBD_SHIFT:0u)|(ctrl_down(k)?KBD_CTRL:0u)|
           ((k->alt_l||k->alt_r)?KBD_ALT:0u)|(k->altgr?KBD_ALTGR:0u)|(k->caps?KBD_CAPS:0u);
}
static unsigned decode(kbd *k,uint8_t byte,uint8_t out[KBD_OUT]);
unsigned kbd_feed(kbd *k,uint8_t byte,uint8_t out[KBD_OUT]) {
    const unsigned extended_key=k->prefix==0xe0 && !k->skip;
    const unsigned counted=!k->skip && byte!=0xe0 && byte!=0xe1 &&
        !(extended_key && ((byte&0x7f)==0x2a || (byte&0x7f)==0x36));
    const unsigned n=decode(k,byte,out);
    k->has_event=counted;
    if(counted) {
        k->event.key=(uint16_t)((byte&0x7fu)|(extended_key?0x100u:0u));
        k->event.down=!(byte&0x80);
        k->event.mods=(uint8_t)mods(k);
        k->event.text_len=0;
        /* Text is the typed character, without an Alt prefix or controls. */
        const unsigned alt_prefix=n>1 && out[0]==27 && (k->alt_l||k->alt_r) && !extended_key;
        const unsigned at=alt_prefix?1:0;
        if(k->event.down && n>at && n-at<=4 && out[at]>=0x20 && out[at]!=0x7f &&
           (alt_prefix || out[0]!=27)) {
            for(unsigned i=at;i<n;i++) k->event.text[k->event.text_len++]=out[i];
        }
    }
    return n;
}
static unsigned decode(kbd *k,uint8_t byte,uint8_t out[KBD_OUT]) {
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
        /* AltGr provides text, not an alternate Ctrl binding. */
        if(k->altgr) return !ctrl_down(k) && cp>0x7f?utf8(cp,out):0;
    }
    if(!cp) return 0;
    if(ctrl_down(k)) {
        if(letter) cp=base_us[code]&0x1fu;
        else if(cp=='[') cp=27;
        else if(cp==' ' || cp=='@' || cp=='2') cp=0;
        else if(cp=='\\') cp=28;
        else if(cp==']') cp=29;
        else if(cp=='6' || cp=='^') cp=0x1e;
        else if(cp=='-' || cp=='_' || cp=='/' || cp=='?') cp=0x1f;
        else if(cp>=0x20 && cp!=0x7f) return 0; /* key event only */
    }
    unsigned n=0;
    if(k->alt_l || k->alt_r) out[n++]=27;
    return n+utf8(cp,out+n);
}

const char *kbd_key_name(uint16_t key) {
    static const char *const special[0x59]={
        [0x01]="escape",[0x0e]="backspace",[0x0f]="tab",[0x1c]="enter",[0x1d]="ctrl",
        [0x2a]="shift",[0x36]="rshift",[0x38]="alt",[0x39]="space",[0x3a]="capslock",
        [0x3b]="f1",[0x3c]="f2",[0x3d]="f3",[0x3e]="f4",[0x3f]="f5",[0x40]="f6",
        [0x41]="f7",[0x42]="f8",[0x43]="f9",[0x44]="f10",[0x45]="numlock",
        [0x46]="scrolllock",[0x47]="kp7",[0x48]="kp8",[0x49]="kp9",[0x4a]="kpminus",
        [0x4b]="kp4",[0x4c]="kp5",[0x4d]="kp6",[0x4e]="kpplus",[0x4f]="kp1",[0x50]="kp2",
        [0x51]="kp3",[0x52]="kp0",[0x53]="kpdot",[0x37]="kpmultiply",[0x56]="iso",
        [0x57]="f11",[0x58]="f12",
    };
    static const char *const ext[0x60]={
        [0x1c]="kpenter",[0x1d]="rctrl",[0x35]="kpdivide",[0x38]="ralt",[0x47]="home",
        [0x48]="up",[0x49]="pageup",[0x4b]="left",[0x4d]="right",[0x4f]="end",
        [0x50]="down",[0x51]="pagedown",[0x52]="insert",[0x53]="delete",[0x5b]="lmeta",
        [0x5c]="rmeta",[0x5d]="menu",[0x37]="printscreen",
    };
    /* Printable keys are named by their US unshifted character. */
    static char one[0x59][2];
    if(key&0x100) {
        const unsigned c=key&0xffu;
        return c<0x60 && ext[c]?ext[c]:"unknown";
    }
    if(key>=0x59) return "unknown";
    if(special[key]) return special[key];
    const uint8_t ch=base_us[key];
    if(ch<0x21 || ch>0x7e) return "unknown";
    one[key][0]=(char)ch; one[key][1]=0;
    return one[key];
}
