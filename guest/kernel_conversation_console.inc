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
                serial_write(r.author==GU_CONVERSATION_OPERATOR?" operator":" agent");
                if(r.author==GU_CONVERSATION_AGENT) {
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
