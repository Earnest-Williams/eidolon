#ifndef EID_PACKAGE_H
#define EID_PACKAGE_H
#include "../src/efs.h"

#include "eid_package_limits.h"
typedef struct { char name[PK_LABEL+1], version[PK_LABEL+1]; uint8_t hash[32]; } pkg_ref;
/* Health runs synchronously with the exact draft held by the controller. */
typedef int (*pkg_health)(void *);
int pkg_install(efs *,const char *,const char *,pkg_health,efs_prepublished,void *,const char **);
int pkg_activate(efs *,const char *,const char *,pkg_health,efs_prepublished,void *,const char **);
enum { PK_QUERY_LIST, PK_QUERY_SHOW, PK_QUERY_PINS };
enum { PK_REPORT_VERSION, PK_REPORT_DEPENDENCY, PK_REPORT_BLOCKER };
typedef struct {
    pkg_ref ref;
    char entry[PK_FILE+1];
    unsigned type, active, strict;
} pkg_report;
typedef void (*pkg_emit)(void *,const pkg_report *);
int pkg_inspect(efs *,unsigned,const char *,const char *,pkg_emit,void *);
#ifdef EIDOLON_PKG_OBJECTS
int pkg_retire(efs *,const char *,const char *,const char **,pkg_report *);
#endif
int pkg_resolve(efs *,unsigned,const pkg_ref *,const char *,pkg_ref *);
int pkg_read_ref(efs *,unsigned,const pkg_ref *,const char *,uint64_t,void *,size_t,size_t *,uint64_t *);
int pkg_read(efs *,unsigned,const char *,const char *,uint64_t,void *,size_t,size_t *,uint64_t *);
#endif
