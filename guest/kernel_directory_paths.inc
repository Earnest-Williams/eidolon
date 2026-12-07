#if defined(EIDOLON_NATIVE_BROKER_FS) || defined(EIDOLON_LAUNCH_RESIDENT)
static size_t dir_name_length(const char *s) {
    size_t n=0;
    while(n<EI_PATH && s[n]) ++n;
    return n==EI_PATH?0:n;
}
/* A directory name is always relative and strictly canonical. EFS also
 * validates the composed path; no path normalization or link traversal. */
static int dir_child(const char *anchor,const char *name,size_t len,char out[EFS_PATH]) {
    const size_t base=dir_name_length(anchor);
    if(!base || !len || base+1+len>=EFS_PATH) return 0;
    for(size_t i=0,start=0;i<=len;i++) {
        unsigned c=i==len?'/':(unsigned char)name[i];
        if(c=='/') {
            size_t n=i-start;
            if(!n || (name[start]=='.' && (n==1 || (n==2 && name[start+1]=='.')))) return 0;
            start=i+1;
        } else if(c<33 || c>126 || c==92) return 0;
    }
    bytes(out,anchor,base); out[base]='/';
    bytes(out+base+1,name,len); out[base+1+len]=0;
    return 1;
}
#endif
