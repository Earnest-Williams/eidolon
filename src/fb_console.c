#include "fb_console.h"

enum { S_TEXT, S_ESC, S_CSI };

unsigned fbc_glyph(uint32_t cp) {
    if(cp>=0x20 && cp<=0x7e) return cp-0x20;
    if(cp>=0xa0 && cp<=0xff) return cp-0x41;
    return FBC_PLACEHOLDER;
}

static void mark(fbc *t,unsigned row) { if(row<t->rows) t->dirty[row]=1; }

static void clear_row(fbc *t,unsigned row,unsigned from,unsigned to) {
    for(unsigned c=from;c<to && c<t->cols;c++) t->cells[row][c]=0;
    mark(t,row);
}

void fbc_init(fbc *t,unsigned cols,unsigned rows) {
    if(cols>FBC_MAX_COLS) cols=FBC_MAX_COLS;
    if(rows>FBC_MAX_ROWS) rows=FBC_MAX_ROWS;
    if(!cols) cols=1;
    if(!rows) rows=1;
    t->cols=cols; t->rows=rows;
    t->col=t->row=t->saved_col=t->saved_row=0;
    t->reverse=0; t->state=S_TEXT; t->nparams=0; t->need=0; t->cp=0;
    for(unsigned r=0;r<rows;r++) clear_row(t,r,0,cols);
    t->all_dirty=1;
}

static void scroll(fbc *t) {
    for(unsigned r=1;r<t->rows;r++)
        for(unsigned c=0;c<t->cols;c++) t->cells[r-1][c]=t->cells[r][c];
    clear_row(t,t->rows-1,0,t->cols);
    if(t->saved_row) --t->saved_row;
    t->all_dirty=1;
}

static void newline(fbc *t) {
    if(t->row+1<t->rows) ++t->row;
    else scroll(t);
}

static void put(fbc *t,unsigned glyph) {
    if(t->col>=t->cols) { t->col=0; newline(t); }
    t->cells[t->row][t->col]=(uint16_t)(glyph|(t->reverse?FBC_REVERSE:0u));
    mark(t,t->row);
    ++t->col;
}

static unsigned param(const fbc *t,unsigned i,unsigned fallback) {
    return i<t->nparams && t->params[i] ? t->params[i] : fallback;
}

static void csi(fbc *t,uint8_t final) {
    unsigned n=param(t,0,1);
    switch(final) {
    case 's': t->saved_col=t->col; t->saved_row=t->row; break;
    case 'u': t->col=t->saved_col; t->row=t->saved_row; break;
    case 'K': clear_row(t,t->row,t->col,t->cols); break;
    case 'J':
        if(t->nparams && t->params[0]==2) {
            for(unsigned r=0;r<t->rows;r++) clear_row(t,r,0,t->cols);
            t->all_dirty=1;
        } else if(!t->nparams || t->params[0]==0) {
            clear_row(t,t->row,t->col,t->cols);
            for(unsigned r=t->row+1;r<t->rows;r++) clear_row(t,r,0,t->cols);
        }
        break;
    case 'H': case 'f': {
        unsigned r=param(t,0,1), c=param(t,1,1);
        t->row=r<=t->rows?r-1:t->rows-1;
        t->col=c<=t->cols?c-1:t->cols-1;
        break;
    }
    case 'A': t->row=n<=t->row?t->row-n:0; break;
    case 'B': t->row=t->row+n<t->rows?t->row+n:t->rows-1; break;
    case 'C': t->col=t->col+n<t->cols?t->col+n:t->cols-1; break;
    case 'D': t->col=n<=t->col?t->col-n:0; break;
    case 'm':
        if(!t->nparams) { t->reverse=0; break; }
        for(unsigned i=0;i<t->nparams && i<4;i++) {
            if(t->params[i]==0 || t->params[i]==27) t->reverse=0;
            else if(t->params[i]==7) t->reverse=1;
        }
        break;
    default: break;
    }
}

static void control(fbc *t,uint8_t b) {
    switch(b) {
    case '\r': t->col=0; break;
    case '\n': newline(t); break;
    case '\b': if(t->col) --t->col; break;
    case '\t': {
        unsigned next=(t->col/8+1)*8;
        while(t->col<next && t->col<t->cols) put(t,0);
        break;
    }
    case 0x1b: t->state=S_ESC; break;
    default: break; /* BEL and other controls are silent */
    }
}

void fbc_feed(fbc *t,uint8_t b) {
    if(t->state==S_ESC) {
        if(b=='[') { t->state=S_CSI; t->nparams=0; t->params[0]=0; return; }
        t->state=S_TEXT; return;
    }
    if(t->state==S_CSI) {
        if(b>='0' && b<='9') {
            if(!t->nparams) t->nparams=1;
            unsigned *p=&t->params[t->nparams<=4?t->nparams-1:3];
            if(*p<10000) *p=*p*10+(unsigned)(b-'0');
            return;
        }
        if(b==';') {
            if(!t->nparams) t->nparams=1;
            if(t->nparams<4) t->params[t->nparams++]=0;
            return;
        }
        if(b>=0x40 && b<=0x7e) { t->state=S_TEXT; csi(t,b); return; }
        if(b>=0x20 && b<0x40) return; /* intermediates/private markers */
        t->state=S_TEXT; /* malformed: drop the sequence */
        return;
    }
    if(t->need) {
        if((b&0xc0)==0x80) {
            t->cp=(t->cp<<6)|(b&0x3fu);
            if(--t->need==0) put(t,fbc_glyph(t->cp));
            return;
        }
        t->need=0;
        put(t,FBC_PLACEHOLDER); /* truncated sequence */
    }
    if(b<0x20 || b==0x7f) { control(t,b); return; }
    if(b<0x80) { put(t,b-0x20u); return; }
    if(b>=0xc2 && b<=0xdf) { t->cp=b&0x1fu; t->need=1; return; }
    if(b>=0xe0 && b<=0xef) { t->cp=b&0x0fu; t->need=2; return; }
    if(b>=0xf0 && b<=0xf4) { t->cp=b&0x07u; t->need=3; return; }
    put(t,FBC_PLACEHOLDER);
}
