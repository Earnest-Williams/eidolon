static void conversation_console_text(const uint8_t *p,unsigned n) {
    static const char hex[]="0123456789abcdef";
    for(unsigned i=0;i<n;i++) {
        const unsigned c=p[i];
        if(c>=32 && c<=126 && c!='"' && c!='\\') {
            char b[2]={(char)c,0};
            serial_write(b);
        } else {
            char b[5]={'\\','x',hex[c>>4],hex[c&15],0};
            serial_write(b);
        }
    }
}
static void conversation_refused(efs_rc rc) {
    serial_write("conversation refused rc="); serial_dec((unsigned)rc,1); serial_write("\n");
}
static void conversation_command(const char *cmd) {
    while(*cmd==' ') ++cmd;
    conversation_log l;
    efs_rc rc=conversation_load(&l);
    if(rc) { conversation_refused(rc); return; }
    if(!*cmd || equals(cmd,"list")) {
        serial_write("conversations count="); serial_dec(l.count,1); serial_write("\n");
        for(unsigned i=0;i<l.count;i++) {
            const conversation_name *name=&l.names[i];
            serial_write("conversation "); serial_dec(name->id,1); serial_write(" ");
            conversation_console_text(conversation_data+name->name_at,name->name_length);
            serial_write("\n");
        }
        return;
    }
    const int reply=prefix(cmd,"reply ");
    if(reply || prefix(cmd,"show ")) {
        const char *id=cmd+(reply?6:5),*end=id;
        while(*end && *end!=' ') ++end;
        uint64_t n;
        if(!launch_decimal(id,(unsigned)(end-id),&n)) { conversation_refused(EFS_PATH_ERROR); return; }
        while(*end==' ') ++end;
        if(!conversation_exists(&l,n)) { conversation_refused(EFS_MISSING); return; }
        if(reply) {
            unsigned count=0;
            while(end[count] && count<=GU_CONVERSATION_TEXT_MAX) ++count;
            if(!count || count>GU_CONVERSATION_TEXT_MAX) { conversation_refused(EFS_LIMIT); return; }
            const conversation_record r={.conversation=n,.utc_ns=conversation_time(),
                                         .author=GU_CONVERSATION_OPERATOR,.length=count};
            rc=conversation_save(&l,&r,end);
            if(rc) { conversation_refused(rc); return; }
            serial_write("conversation reply recorded id="); serial_dec(n,1);
            serial_write(" sequence="); serial_dec(l.records+1,1); serial_write("\n");
            return;
        }
        if(*end) { conversation_refused(EFS_PATH_ERROR); return; }
        serial_write("conversation show id="); serial_dec(n,1); serial_write("\n");
        unsigned sequence=0;
        for(unsigned at=CONVERSATION_HEADER;at<l.size;) {
            conversation_record r;
            bytes(&r,conversation_data+at,sizeof(r)); at+=sizeof(r);
            ++sequence;
            if(r.conversation==n && r.author) {
                serial_write("entry "); serial_dec(sequence,1);
                stamp_write(" utc=",r.utc_ns);
                serial_write(r.author==GU_CONVERSATION_AGENT?" agent":
                             r.author==CONVERSATION_HOST_OPERATOR?" operator host":
                             r.author==GU_CONVERSATION_PUBLICATION?" publication":" operator");
                if(r.author==GU_CONVERSATION_AGENT || r.author==GU_CONVERSATION_PUBLICATION) {
                    efs_oid oid;
                    bytes(oid.bytes,r.executable,sizeof(oid.bytes));
                    serial_write(" executable="); oid_write(&oid);
                }
                serial_write(" text=\"");
                conversation_console_text(conversation_data+at,r.length);
                serial_write("\"\n");
            }
            at+=r.length;
        }
        return;
    }
    serial_write("usage: conversation list | show ID | reply ID TEXT\n");
}

#ifdef EIDOLON_MODEL_LINK
_Static_assert(1+40+GU_CONVERSATION_TEXT_MAX<=MW_INBOX_MAX &&
               1+CONVERSATION_COUNT*(9+GU_CONVERSATION_NAME_MAX)<=MW_INBOX_MAX,
               "inbox reply bounds");
static unsigned inbox_service(const mw_frame *frame,uint8_t *out) {
    const uint8_t *data=frame->payload;
    const unsigned n=frame->length;
    const unsigned kind=frame->kind;
    if((kind==MW_INBOX_LIST && n) || (kind==MW_INBOX_READ && n!=16) ||
       (kind==MW_INBOX_APPEND && (n<=8 || n>8+GU_CONVERSATION_TEXT_MAX))) {
        out[0]=EFS_PATH_ERROR;
        return 1;
    }
    conversation_log l;
    const efs_rc rc=conversation_load(&l);
    out[0]=(uint8_t)rc;
    if(rc) return 1;
    unsigned pos=1;
    if(kind==MW_INBOX_LIST) {
        for(unsigned i=0;i<l.count;i++) {
            const conversation_name *item=&l.names[i];
            mw_put(out+pos,8,item->id); pos+=8;
            out[pos++]=(uint8_t)item->name_length;
            bytes(out+pos,conversation_data+item->name_at,item->name_length);
            pos+=item->name_length;
        }
        return pos;
    }
    const uint64_t id=mw_get(data,8);
    if(!conversation_exists(&l,id)) {
        out[0]=EFS_MISSING;
        return 1;
    }
    if(kind==MW_INBOX_APPEND) {
        const conversation_record r={.conversation=id,.utc_ns=conversation_time(),
                                     .author=CONVERSATION_HOST_OPERATOR,.length=n-8};
        out[0]=(uint8_t)conversation_save(&l,&r,data+8);
        if(out[0]) return 1;
        mw_put(out+1,8,l.records+1);
        return 9;
    }
    const uint64_t after=mw_get(data+8,8);
    if(after>l.records) {
        out[0]=EFS_PATH_ERROR;
        return 1;
    }
    unsigned sequence=0;
    for(unsigned at=CONVERSATION_HEADER;at<l.size;) {
        conversation_record r;
        bytes(&r,conversation_data+at,sizeof(r)); at+=sizeof(r);
        ++sequence;
        if(r.author && r.conversation==id && sequence>after) {
            mw_put(out+1,8,sequence);
            mw_put(out+9,8,r.utc_ns);
            bytes(out+17,r.executable,sizeof(r.executable));
            mw_put(out+33,4,r.author);
            mw_put(out+37,4,r.length);
            bytes(out+41,conversation_data+at,r.length);
            return 41+r.length;
        }
        at+=r.length;
    }
    return 1;
}
#endif
