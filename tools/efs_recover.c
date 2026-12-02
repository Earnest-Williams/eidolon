/* efs-recover: report or lift the EidolonFS namespace recovery quarantine on
 * a raw EFS image (4096-byte blocks, EFS at block 0), without hand-editing.
 *
 *   efs-recover IMAGE                       report only; never writes
 *   efs-recover --accept-surviving IMAGE    republish the surviving generation
 *
 * Exit status: 0 writable (or made writable), 2 quarantined (report mode),
 * 3 read-only for another reason or acceptance refused, 1 usage or I/O
 * error, or the image is in use by another process (acceptance only).
 * Locking follows QEMU's convention of open-file-description locks, so an
 * image held open by a running VM is never written behind its back.
 * Built from src/efs.c, so it applies exactly the kernel's mount rules.
 * See docs/eidolonfs-namespace-prototype.md, "Recovery quarantine".
 */
#define _FILE_OFFSET_BITS 64
#define _GNU_SOURCE /* F_OFD_SETLK, F_OFD_GETLK */
#include "efs.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/random.h>
#include <unistd.h>

static efs f; /* large; zero-initialised as efs_mount requires */
static int fd = -1;
static unsigned refused_writes;

static int image_read(void *ctx, uint64_t n, void *p) {
    (void)ctx;
    return pread(fd, p, EFS_BLOCK, (off_t)(n * EFS_BLOCK)) == EFS_BLOCK;
}
static int image_write(void *ctx, uint64_t n, const void *p) {
    (void)ctx;
    return pwrite(fd, p, EFS_BLOCK, (off_t)(n * EFS_BLOCK)) == EFS_BLOCK;
}
/* Report mode: the device offers write so mount computes the quarantine
 * state honestly, but any attempt is refused and counted. */
static int refuse_write(void *ctx, uint64_t n, const void *p) {
    (void)ctx; (void)n; (void)p;
    ++refused_writes;
    return 0;
}
static int image_flush(void *ctx) {
    (void)ctx;
    return fsync(fd) == 0;
}

/* Another process (for example QEMU) holding any lock on the image means it
 * is in use. Acceptance takes and keeps an exclusive lock on the whole file,
 * which also stops a VM from opening the image mid-recovery. Report mode
 * only probes, because it never writes. Returns 1 if the image is free. */
static int image_free(int take) {
    struct flock l = {.l_type = F_WRLCK, .l_whence = SEEK_SET, .l_start = 0, .l_len = 0};
    if (take) return fcntl(fd, F_OFD_SETLK, &l) == 0;
    if (fcntl(fd, F_OFD_GETLK, &l)) return 1; /* cannot tell; reading is harmless */
    return l.l_type == F_UNLCK;
}

static const char *rc_name(efs_rc rc) {
    static const char *const names[] = {"ok", "I/O error", "format error", "path error",
        "missing", "exists", "wrong kind", "limit", "wrong state", "stopped",
        "unsupported", "denied", "stale"};
    return (unsigned)rc < sizeof(names) / sizeof(names[0]) ? names[rc] : "unknown";
}
static const char *mode_name(unsigned mode) {
    return mode == EFS_NS_RANDOM128 ? "namespace, random 128-bit IDs"
         : mode == EFS_NS_SEQUENTIAL ? "namespace, sequential IDs (pre-random format)"
         : "no namespace";
}

/* Returns the exit status for the volume's current state. */
static int report(const char *path) {
    const efs_root *r = &f.roots[f.active];
    printf("image:      %s (%llu blocks)\n", path, (unsigned long long)f.dev.blocks);
    printf("generation: %llu (%s)\n", (unsigned long long)efs_generation(&f), mode_name(r->namespace_mode));
    if (f.dev.write) {
        printf("state:      writable\n");
        return 0;
    }
    if (efs_namespace_quarantined(&f)) {
        printf("state:      QUARANTINED (recovery quarantine)\n\n"
               "The other superblock or its root bank is damaged, so this volume cannot\n"
               "prove that the damaged copy never held a newer, published generation.\n"
               "Writes are withheld so that generation's identities are never reused.\n"
               "The surviving generation above is intact and readable.\n\n");
        if (r->namespace_mode == EFS_NS_SEQUENTIAL) {
            printf("This volume uses sequential IDs, which may have been handed out beyond the\n"
                   "volume, so acceptance is refused. Copy its contents to a new volume.\n");
            return 3;
        }
        printf("To keep the surviving generation and resume writing, run:\n"
               "  efs-recover --accept-surviving %s\n"
               "This permanently discards whatever the damaged side held. After a power\n"
               "cut during a commit that is the interrupted commit, which never completed.\n"
               "After media damage it may be the most recent completed commit.\n", path);
        return 2;
    }
    if (f.pin_damaged)
        printf("state:      read-only: a retained pin is damaged or inconsistent\n"
               "            (not a recovery quarantine; --accept-surviving does not apply)\n");
    else
        printf("state:      read-only: the volume carries read-only feature flags\n"
               "            (not a recovery quarantine; --accept-surviving does not apply)\n");
    return 3;
}

static int image_entropy(void *ctx, uint8_t out[16]) {
    (void)ctx;
    for (size_t n = 0; n < 16;) {
        ssize_t got = getrandom(out + n, 16 - n, 0);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return 0;
        n += (size_t)got;
    }
    return 1;
}

static int usage(void) {
    fprintf(stderr, "usage: efs-recover [--accept-surviving] IMAGE\n");
    return 1;
}

int main(int argc, char **argv) {
    int accept = 0;
    const char *path = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--accept-surviving")) accept = 1;
        else if (argv[i][0] == '-' || path) return usage();
        else path = argv[i];
    }
    if (!path) return usage();

    fd = open(path, accept ? O_RDWR : O_RDONLY);
    if (fd < 0) { fprintf(stderr, "efs-recover: %s: %s\n", path, strerror(errno)); return 1; }
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size % EFS_BLOCK) {
        fprintf(stderr, "efs-recover: %s: expected a regular file of whole %d-byte blocks\n",
                path, EFS_BLOCK);
        return 1;
    }
    if (!image_free(accept)) {
        if (accept) {
            fprintf(stderr, "efs-recover: %s is in use by another process (for example a running\n"
                            "VM); stop it before accepting. Nothing was written.\n", path);
            return 1;
        }
        fprintf(stderr, "efs-recover: warning: %s is in use by another process; this report\n"
                        "may not reflect its current state.\n", path);
    }
    efs_device dev = {0, (uint64_t)st.st_size / EFS_BLOCK, image_read,
                      accept ? image_write : refuse_write, image_flush};
    efs_rc rc = efs_mount(&f, dev);
    if (rc) { fprintf(stderr, "efs-recover: cannot mount %s: %s\n", path, rc_name(rc)); return 1; }

    if (!accept) {
        int status = report(path);
        if (refused_writes) {
            fprintf(stderr, "efs-recover: internal error: report mode attempted %u write(s)\n",
                    refused_writes);
            return 1;
        }
        return status;
    }

    if (!efs_namespace_quarantined(&f)) {
        int status = report(path);
        printf("\nNothing to accept: the volume is not in recovery quarantine.\n");
        return status;
    }
    const uint64_t before = efs_generation(&f);
    efs_set_entropy(&f, image_entropy, 0);
    rc = efs_namespace_accept_surviving(&f, 0, 0);
    if (rc) {
        report(path);
        fprintf(stderr, "efs-recover: acceptance refused or failed: %s; the quarantine remains\n",
                rc_name(rc));
        return rc == EFS_UNSUPPORTED || rc == EFS_STATE ? 3 : 1;
    }
    /* Prove the result independently of this mount. */
    if (efs_mount(&f, dev) || !f.dev.write || efs_namespace_quarantined(&f)) {
        fprintf(stderr, "efs-recover: published, but the remount is still not writable\n");
        return 1;
    }
    uint8_t lineage[16];
    uint64_t since;
    if (efs_lineage(&f, lineage, &since)) {
        fprintf(stderr, "efs-recover: published, but the lineage could not be read\n");
        return 1;
    }
    printf("lineage:    ");
    for (size_t i = 0; i < sizeof(lineage); i++) printf("%02x", (unsigned)lineage[i]);
    printf(" since=%llu\n", (unsigned long long)since);
    printf("accepted:   generation %llu republished as %llu; the volume is writable\n",
           (unsigned long long)before, (unsigned long long)efs_generation(&f));
    return 0;
}
