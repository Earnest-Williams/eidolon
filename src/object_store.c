#include "object_store.h"
#include "hash.h"
static uint8_t object[ES_BYTES];

static unsigned le32(const uint8_t *p) {
    return p[0]|((unsigned)p[1]<<8)|((unsigned)p[2]<<16)|((unsigned)p[3]<<24);
}
static int same(const uint8_t *a,const uint8_t *b,unsigned n) {
    for (unsigned i=0;i<n;++i) if (a[i]!=b[i]) return 0;
    return 1;
}
static int zero(const uint8_t *p,unsigned n) {
    for (unsigned i=0;i<n;++i) if (p[i]) return 0;
    return 1;
}
static int name_ok(const uint8_t *p) {
    unsigned n=0,segment=0;
    for (;n<24 && p[n];++n) {
        unsigned c=p[n];
        if (c=='/') { if (!segment) return 0; segment=0; continue; }
        if ((c>='a' && c<='z') || (c>='0' && c<='9') || c=='_' || c=='-') { ++segment; continue; }
        if (c!='.' || !segment) return 0;
        ++segment;
    }
    return n<24 && segment && zero(p+n,24-n);
}
int es_decode(const uint8_t *p,struct es_manifest *m) {
    if (!same(p,(const uint8_t *)"EIDOBJ01",8) || !zero(p+12,4)) return 0;
    unsigned count=le32(p+8);
    if (!count || count>ES_MAX || !zero(p+16+64*count,(ES_MAX-count)*64)) return 0;
    for (unsigned i=0;i<count;++i) {
        const uint8_t *q=p+16+64*i;
        unsigned n=le32(q+24);
        if (!name_ok(q) || !n || n>ES_BYTES || !zero(q+28,4)) return 0;
        for (unsigned j=0;j<i;++j) if (same(q,(const uint8_t *)m->entry[j].name,24)) return 0;
        for (unsigned k=0;k<24;++k) m->entry[i].name[k]=(char)q[k];
        for (unsigned k=0;k<32;++k) m->entry[i].hash[k]=q[32+k];
        m->entry[i].size=n;
    }
    m->count=count; return 1;
}
static int read_obj(const struct es_disk *d,unsigned first,unsigned at,const struct es_entry *e) {
    if (!e->size || e->size>ES_BYTES || at>=ES_MAX) return 0;
    unsigned sectors=(e->size+ES_SECTOR-1)/ES_SECTOR;
    for (unsigned i=0;i<sectors;++i)
        if (!d->read(d->ctx,first+ES_EXTENT*at+i,object+i*ES_SECTOR)) return 0;
    uint8_t digest[32];
    tw_hash(object,e->size,digest);
    return zero(object+e->size,sectors*ES_SECTOR-e->size) && same(digest,e->hash,32);
}
int es_verify(const struct es_disk *d,unsigned first,const struct es_manifest *m) {
    if (!m->count || m->count>ES_MAX) return 0;
    for (unsigned i=0;i<m->count;++i) if (!read_obj(d,first,i,&m->entry[i])) return 0;
    return 1;
}
int es_copy(const struct es_disk *d,const struct es_manifest *m) {
    /* The application adapter selects the inactive slot; this function only
       verifies and copies an imported object one extent at a time. */
    if (!m->count || m->count>ES_MAX || !d->write) return 0;
    for (unsigned i=0;i<m->count;++i) {
        const struct es_entry *e=&m->entry[i];
        if (!read_obj(d,ES_IMPORT,i,e)) return 0;
        unsigned sectors=(e->size+ES_SECTOR-1)/ES_SECTOR;
        for (unsigned j=0;j<sectors;++j)
            if (!d->write(d->ctx,j+ES_EXTENT*i,object+j*ES_SECTOR)) return 0;
    }
    return 1;
}
int es_open(const struct es_disk *d,unsigned first,const struct es_manifest *m,const char *name,
            const uint8_t **data,unsigned *size) {
    if (m->count>ES_MAX) return 0;
    for (unsigned i=0;i<m->count;++i) {
        const struct es_entry *e=&m->entry[i];
        unsigned j=0;
        while (j<24 && name[j] && name[j]==e->name[j]) ++j;
        if (j==24 || name[j] || e->name[j]) continue;
        if (!read_obj(d,first,i,e)) return 0;
        *data=object; *size=e->size; return 1;
    }
    return 0;
}
