/* One input byte from the keyboard (including the rest of a decoded key
   sequence) or the serial line, or -1. */
static int input_byte(void) {
#ifdef EIDOLON_GUEST_NATIVE
    const int key=console_key();
    if(key>=0) return key;
#endif
    if(x86_in8(0x3fd)&1) return x86_in8(0x3f8);
    return -1;
}
/* A launch's deadline while it waits for input (0: none). A wait for a line
   or a key ends when it passes, so blocking input cannot outlive the time
   budget; the worker then reports the timeout. */
enum { INPUT_EXPIRED=0x100 };
#ifdef EIDOLON_GUEST_NATIVE
static int input_expired(void) {
    return worker_sandbox.input_deadline_ns && boot_clock.calibrated &&
           clk_monotonic_ns(&boot_clock)>=worker_sandbox.input_deadline_ns;
}
#else
static int input_expired(void) { return 0; }
#endif
#ifdef EIDOLON_GUEST_NATIVE
/* Nothing to read: draw what was printed, then sleep until an interrupt
   if every input source can raise one, otherwise spin politely. The check
   and the HLT run with interrupts off, and STI's one-instruction shadow
   covers the HLT, so an interrupt in between still wakes it. */
#ifdef EIDOLON_AP_EXEC
enum { BACKGROUND_NONE, BACKGROUND_WAIT, BACKGROUND_READY };
static int background_tick(void);
static void background_idle(void);
#endif
static void input_idle(void) {
    console_flush();
#ifdef EIDOLON_AP_EXEC
    const int background=background_tick();
    if(background!=BACKGROUND_NONE) {
        if(background==BACKGROUND_WAIT) background_idle();
        return;
    }
#endif
    if(irq_idle && !(x86_in8(0x3fd)&1) && !console_input_pending()) {
        /* A pending deadline needs a timed wake to be noticed. */
        if(console_usb_keyboard() || worker_sandbox.input_deadline_ns) timed_sleep();
        else __asm__ volatile("sti; hlt; cli":::"memory");
    }
    else __asm__ volatile("pause");
}
#endif
static unsigned serial_input(void) {
    for(;;) {
        const int c=input_byte();
        if(c>=0) return (unsigned)c;
        if(input_expired()) return INPUT_EXPIRED;
#ifdef EIDOLON_GUEST_NATIVE
        input_idle();
#else
        __asm__ volatile("pause");
#endif
    }
}

static uint64_t serial_clock(void) {
    uint32_t lo,hi;
    __asm__ volatile("rdtsc":"=a"(lo),"=d"(hi));
    return ((uint64_t)hi<<32)|lo;
}

/* Q35/PC PIT channel 2: two 50 ms one-shots on the fixed 1.193182 MHz
   clock. Leave the scheduler's APIC timer and PIT IRQ0 alone. The TSC
   guard is only for a missing/stalled PIT, not the normal time source. */
static int escape_byte(void) {
    int ready=input_byte();
    if(ready>=0) return ready;
    const unsigned port=0x61, count=59659;
    const uint8_t saved=x86_in8(port)&3;
    const uint64_t start=serial_clock();
    int result=-1;
    for(unsigned half=0;half<2;half++) {
        x86_out8(port,0); /* Gate low and disconnect the speaker. */
        x86_out8(0x43,0xb0); /* Channel 2, lo/hi count, mode 0. */
        x86_out8(0x42,(uint8_t)count);
        x86_out8(0x42,(uint8_t)(count>>8));
        x86_out8(port,1);
        while(!(x86_in8(port)&0x20)) {
            if((ready=input_byte())>=0) { result=ready; goto done; }
            if(serial_clock()-start>=UINT64_C(2000000000)) goto done;
            __asm__ volatile("pause");
        }
    }
done:
    x86_out8(port,saved);
    return result;
}

static int escape_key(void) {
    int c=escape_byte();
    if(c=='[' || c=='O') { /* CSI or SS3: parameters/intermediates then final. */
        do { c=escape_byte(); } while(c>=0x20 && c<0x40);
        if(c>=0x40 && c<=0x7e) return -1;
    } else if(c==']' || c=='P' || c=='_' || c=='^' || c=='X') {
        /* Terminal string: discard through ST or BEL without echoing it. */
        int prev=0;
        while((c=escape_byte())>=0 && c!='\r' && c!='\n') {
            if(c==7 || (prev==27 && c=='\\')) return -1;
            prev=c;
        }
    } else if(c>=0x20 && c<=0x7e) return -1; /* Alt + printable. */
    return c; /* Preserve a delimiter or ordinary control key. */
}

/* Number of bytes in a complete scalar, 0 for an incomplete prefix, and
   -1 for a malformed leading byte. Excludes overlongs, surrogates, > U+10FFFF. */
static int utf8_unit(const char *p,unsigned n) {
    unsigned c=(uint8_t)p[0];
    if(c<0x80) return 1;
    unsigned want=c>=0xc2 && c<=0xdf?2:c>=0xe0 && c<=0xef?3:c>=0xf0 && c<=0xf4?4:0;
    if(!want) return -1;
    for(unsigned i=1;i<n && i<want;i++) {
        unsigned b=(uint8_t)p[i];
        unsigned lo=i==1 && c==0xe0?0xa0:i==1 && c==0xf0?0x90:0x80;
        unsigned hi=i==1 && c==0xed?0x9f:i==1 && c==0xf4?0x8f:0xbf;
        if(b<lo || b>hi) return -1;
    }
    return n<want?0:(int)want;
}

static int unsupported_byte(unsigned c) { return c!='\t' && (c<32 || c>126); }
static void editor_hex(unsigned c) {
    static const char digits[]="0123456789ABCDEF";
    (void)serial_put_checked((uint8_t)digits[c>>4]);
    (void)serial_put_checked((uint8_t)digits[c&15]);
}

static int editor_invisible(const char *p,int len) {
    unsigned cp=(uint8_t)p[0]&((1u<<(7-len))-1);
    for(int i=1;i<len;i++) cp=(cp<<6)|((uint8_t)p[i]&63);
    unsigned lo=0,hi=sizeof(console_invisible)/sizeof(console_invisible[0]);
    while(lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        if(cp<console_invisible[mid][0]) hi=mid;
        else if(cp>console_invisible[mid][1]) lo=mid+1;
        else return 1;
    }
    return 0;
}

static unsigned editor_echo(const char *b,unsigned at,unsigned n,int final) {
    while(at<n) {
        unsigned c=(uint8_t)b[at];
        if(!unsupported_byte(c)) {
            (void)serial_put_checked((uint8_t)c);
            ++at; continue;
        }
        int len=utf8_unit(b+at,n-at);
        if(!len && !final) break;
        serial_write("\033[7m");
        if(len>1 && !editor_invisible(b+at,len)) {
            for(int j=0;j<len;j++) (void)serial_put_checked((uint8_t)b[at++]);
        } else {
            serial_write("<");
            for(int j=0;j<(len>1?len:1);j++) {
                if(j) serial_write(" ");
                editor_hex((uint8_t)b[at++]);
            }
            serial_write(">");
        }
        serial_write("\033[0m");
    }
    return at;
}

/* Save the insertion point after the prompt, so redraw handles real tabs
   and terminal-dependent UTF-8 character widths without guessing columns. */
static unsigned editor_redraw(const char *b,unsigned n) {
    serial_write("\033[u\033[J");
    return editor_echo(b,0,n,0);
}

static void editor_position(unsigned pos) {
    char decimal[12];
    unsigned n=sizeof(decimal)-1;
    decimal[n]=0;
    do { decimal[--n]=(char)('0'+pos%10); pos/=10; } while(pos);
    serial_write(decimal+n);
}

/* Reprint the prompt and the retained line after a refused Enter. */
static unsigned editor_resume(const char *b,unsigned n,const char *prompt,int *finalized) {
    serial_write(prompt); serial_write("\033[s");
    unsigned shown=editor_echo(b,0,n,0);
    *finalized=shown<n;
    return *finalized?editor_echo(b,shown,n,1):shown;
}

/* Interactive editing never submits anything but the displayed line. At the
   limit each further key rings the bell and is counted, not inserted. Enter
   then refuses the line, so a terminal paste whose tail did not fit cannot
   run as a truncated prefix; Backspace, DEL or Ctrl-U shows the user has
   edited the line and clears the count. */
static unsigned edit_line(char *b,unsigned cap,const char *prompt,int *skip_lf) {
    unsigned n=0, shown=0, refused=0;
    int finalized=0;
    serial_write("\033[s");
    for(;;) {
        int c=(int)serial_input();
        if(c==INPUT_EXPIRED) { serial_write("\n"); b[0]=0; return GU_LINE_REJECTED(cap); }
        if(*skip_lf) { *skip_lf=0; if(c=='\n') continue; }
        if(c==27) {
            (void)serial_put_checked('\a');
            c=escape_key();
            if(c<0) continue;
        }
        if(c=='\r' || c=='\n') {
            *skip_lf=c=='\r';
            (void)editor_echo(b,shown,n,1);
            unsigned bad=0;
            while(bad<n && !unsupported_byte((uint8_t)b[bad])) ++bad;
            if(bad<n) {
                int len=utf8_unit(b+bad,n-bad);
                (void)serial_put_checked('\a');
                serial_write("\ninput not submitted: unsupported bytes ");
                for(int j=0;j<(len>1?len:1);j++) {
                    if(j) serial_write(" ");
                    serial_write("0x"); editor_hex((uint8_t)b[bad+(unsigned)j]);
                }
                serial_write(" at byte "); editor_position(bad+1);
                serial_write(" (printable ASCII only)\n");
                shown=editor_resume(b,n,prompt,&finalized);
                continue;
            }
            if(refused) {
                (void)serial_put_checked('\a');
                serial_write("\ninput not submitted: ");
                editor_position(refused);
                serial_write(refused==1?" byte":" bytes");
                serial_write(" past the ");
                editor_position(cap-1);
                serial_write("-byte limit ");
                serial_write(refused==1?"was":"were");
                serial_write(" not inserted; edit the line or press Ctrl-U\n");
                shown=editor_resume(b,n,prompt,&finalized);
                continue;
            }
            serial_write("\n"); b[n]=0;
            return n;
        }
        if(c==21) { n=0; refused=0; finalized=0; shown=editor_redraw(b,n); continue; }
        if(c==8 || c==127) {
            refused=0;
            if(n) {
                unsigned at=0,last=0;
                while(at<n) {
                    last=at;
                    int len=utf8_unit(b+at,n-at);
                    at+=len>1?(unsigned)len:1u;
                }
                n=last; finalized=0; shown=editor_redraw(b,n);
            }
            continue;
        }
        if(c=='\t') {
            unsigned i=0;
            while(i<n && (b[i]==' ' || b[i]=='\t')) ++i;
            if(i!=n) { (void)serial_put_checked('\a'); continue; }
        }
        if(n==cap-1) {
            (void)serial_put_checked('\a');
            if(refused!=~0u) ++refused;
            continue;
        }
        b[n++]=(char)c;
        shown=finalized?editor_redraw(b,n):editor_echo(b,shown,n,0);
        finalized=0;
    }
}

#if !defined(EIDOLON_BROKER)
static const char *line_prompt(uint64_t hint) {
    switch(hint) {
    case GU_PROMPT_NATIVE_LUAU: return "luau> ";
    case GU_PROMPT_CONTINUE: return "...> ";
    case GU_PROMPT_NATIVE_VM: return "luau-native> ";
    case GU_PROMPT_NATIVE_PROBE: return "native> ";
    case GU_PROMPT_GLIBC: return "eid> ";
    case GU_PROMPT_EDITOR: return "edit> ";
    case GU_PROMPT_EDITOR_TEXT: return "text> ";
    default: return "eid-c> ";
    }
}
#endif

/* Return cap for overflow (legacy bounded prefix), or cap+1 for an
   unsupported byte (empty buffer). Both results consume the whole line.
   The interactive editor returns neither: it keeps a refused line open.
   Report bad bytes here so every controller and worker input path agrees. */
static unsigned line(char *b,unsigned cap,int echo,int literal,const char *prompt) {
    static int skip_lf;
    if(prompt) serial_write(prompt);
    if(echo && !literal) return edit_line(b,cap,prompt,&skip_lf);
    unsigned n=0, unsupported=256;
    int long_line=0;
    while(1) {
        unsigned c=serial_input();
        if(c==INPUT_EXPIRED) { serial_write("\n"); b[0]=0; return GU_LINE_REJECTED(cap); }
        if(skip_lf) { skip_lf=0; if(c=='\n') continue; }
        if(c=='\r' || c=='\n') {
            skip_lf=c=='\r';
            if(echo) serial_write("\n");
            if(unsupported!=256) {
                b[0]=0;
                serial_write("input rejected: unsupported byte 0x");
                serial_hex_width(unsupported,2);
                serial_write(" (printable ASCII only)\n");
                return GU_LINE_REJECTED(cap);
            }
            b[n]=0; return long_line?cap:n;
        }
        if(unsupported!=256) continue;
        if(!literal && (c==8 || c==127)) {
            if(n && !long_line) {
                --n;
                if(echo) serial_write("\b \b");
            }
            continue;
        }
        if((c<32 || c>126) && !(literal && c=='\t')) {
            unsupported=c;
            if(!long_line && echo) (void)serial_put_checked('\a');
            continue;
        }
        if(long_line) continue;
        if(n<cap-1) {
            b[n++]=(char)c;
            if(echo) (void)serial_put_checked((uint8_t)c);
        } else {
            long_line=1;
            if(echo) (void)serial_put_checked('\a');
        }
    }
}
#ifdef EIDOLON_BROKER
unsigned b_line(char *b) { return line(b,GU_LINE_BYTES,0,0,0); }
#endif
