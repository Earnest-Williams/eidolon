#define EIDOLON_CLOCK_HOST 1
#include "log.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint64_t mono_now=1500000000, wall_now=UINT64_C(1709210096000000000);
static uint64_t mono(void *ctx) { (void)ctx; return mono_now; }
static uint64_t wall(void *ctx) { (void)ctx; return wall_now; }
static log_state l;
static char a[8192], b[8192];

static char sunk[1024];
static size_t sunk_n;
static void sink(const log_entry *e,void *ctx) {
    assert(ctx==&sunk_n);
    for(unsigned i=0;i<e->len;i++) sunk[sunk_n++]=e->text[i];
    sunk[sunk_n++]='|';
}
static void say(const char *s) {
    for(;*s;s++) log_byte(&l,(uint8_t)*s);
}

int main(void) {
    log_init(&l,mono,wall,0);
    log_set_sink(&l,sink,&sunk_n);
    assert(log_first(&l)==1 && !log_get(&l,1) && !log_get(&l,0));
    /* Bytes outside an open entry are not logged. */
    say("ignored\n");
    assert(l.next==1);
    /* One capture, two lines: two entries; CR dropped; control bytes '?'. */
    log_begin(&l,LOG_CLOCK,LOG_INFO);
    say("EIDOLON_CLOCK tsc_hz=1\r\nEIDOLON_ENTROPY\x01ok\n");
    log_end(&l);
    const log_entry *e=log_get(&l,1);
    assert(e && e->subsystem==LOG_CLOCK && e->level==LOG_INFO && e->len==22 &&
           !memcmp(e->text,"EIDOLON_CLOCK tsc_hz=1",22) && e->mono_ns==1500000000);
    e=log_get(&l,2);
    assert(e && !memcmp(e->text,"EIDOLON_ENTROPY?ok",18));
    /* Nested begin shares the outer entry; an unterminated line commits at end. */
    log_begin(&l,LOG_STORAGE,LOG_WARN);
    say("outer ");
    log_begin(&l,LOG_RECEIPTS,LOG_ERROR);
    say("inner");
    log_end(&l);
    assert(l.next==3);
    log_end(&l);
    e=log_get(&l,3);
    assert(e && e->subsystem==LOG_STORAGE && e->level==LOG_WARN && e->len==11);
    /* The sink saw each entry once, in order, as it was committed. */
    assert(sunk_n==strlen("EIDOLON_CLOCK tsc_hz=1|EIDOLON_ENTROPY?ok|outer inner|") &&
           !memcmp(sunk,"EIDOLON_CLOCK tsc_hz=1|EIDOLON_ENTROPY?ok|outer inner|",sunk_n));
    log_set_sink(&l,0,0);
    /* Truncation at LOG_TEXT, marked. */
    log_begin(&l,LOG_KERNEL,LOG_DEBUG);
    for(unsigned i=0;i<300;i++) log_byte(&l,'x');
    log_end(&l);
    e=log_get(&l,4);
    assert(e->len==LOG_TEXT && (e->flags&LOG_TRUNCATED));
    /* Formatting. */
    char line[400];
    size_t n=log_format(log_get(&l,1),UINT64_C(0x1234),line,sizeof(line));
    const char *want="boot=0000000000001234 seq=1 mono=1.500000000 wall=2024-02-29T12:34:56Z clock.info EIDOLON_CLOCK tsc_hz=1\n";
    assert(n==strlen(want) && !memcmp(line,want,n));
    assert(!log_format(log_get(&l,1),0,line,20));
    wall_now=0;
    log_text(&l,LOG_LOG,LOG_INFO,"no wall clock");
    n=log_format(log_get(&l,5),0,line,sizeof(line));
    assert(strstr(line,"wall=unknown log.info no wall clock\n"));
    n=log_format(log_get(&l,4),0,line,sizeof(line));
    assert(strstr(line," [truncated]\n"));
    /* Wrap: oldest entries are overwritten; the gap is visible. */
    for(unsigned i=0;i<LOG_ENTRIES+10;i++) log_text(&l,LOG_KERNEL,LOG_INFO,"tick");
    assert(l.next==6+LOG_ENTRIES+10 && log_first(&l)==l.next-LOG_ENTRIES);
    assert(!log_get(&l,1) && log_get(&l,l.next-1));
    /* Persistence: appends only entries after the last saved one. */
    uint64_t last=0;
    size_t first=log_persist("",0,&l,0,7,a,sizeof(a),&last);
    assert(last==l.next-1 && first<=sizeof(a) && a[first-1]=='\n');
    size_t again=log_persist(a,first,&l,last,7,b,sizeof(b),&last);
    assert(again==first && !memcmp(a,b,first)); /* nothing new */
    log_text(&l,LOG_LOG,LOG_INFO,"after save");
    size_t more=log_persist(b,again,&l,last,7,a,sizeof(a),&last);
    assert(last==l.next-1 && strstr(a,"log.info after save\n"));
    assert(more<=sizeof(a));
    /* Bounded: only the newest whole lines fit, oldest dropped at a line edge. */
    size_t small=log_persist(a,more,&l,0,7,b,600,&last);
    assert(small<=600 && small>0 && b[small-1]=='\n');
    assert(!memcmp(b+small-strlen("log.info after save\n"),"log.info after save\n",strlen("log.info after save\n")));
    assert(!memcmp(b,"boot=",5));
    /* An unterminated old tail is not kept as a line. */
    size_t tail=log_persist("boot=x seq=1 partial",20,&l,l.next-1,7,a,sizeof(a),&last);
    assert(tail==0);
    printf("Log ring: capture, nesting, sink, truncation, wrap gaps, line format, bounded persistence PASS\n");
    return 0;
}
