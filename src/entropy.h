#ifndef EIDOLON_ENTROPY_H
#define EIDOLON_ENTROPY_H
#include <stddef.h>
#include <stdint.h>

/* Trusted kernel entropy. A raw source yields 64-bit samples; every sample
 * passes two continuous health tests (NIST SP 800-90B section 4.4) before it
 * is conditioned with SHA-256. A health failure latches: the source stays
 * refused until it is initialised again, so a stuck generator can never be
 * mistaken for a slow one. A source that is only temporarily empty (RDRAND
 * or RDSEED clearing CF) is retried a bounded number of times and then
 * reported as unavailable for that call, without latching.
 *
 * The assumed min-entropy is 6 bits per output byte of a raw sample, below
 * what Intel and AMD claim. Raising the assumption makes the tests stricter;
 * lowering it makes them more tolerant. */
enum ent_source { ENT_NONE, ENT_RDSEED, ENT_RDRAND, ENT_TEST };
enum ent_status { ENT_OK, ENT_UNAVAILABLE, ENT_REPETITION, ENT_PROPORTION, ENT_STARTUP };
enum { ENT_RCT_CUTOFF=2, ENT_APT_WINDOW=512, ENT_APT_CUTOFF=26, ENT_STARTUP_SAMPLES=1024,
       ENT_SAMPLES_PER_BLOCK=8, ENT_BLOCK=32 };

/* Return 1 with a sample, 0 when the source is temporarily empty. */
typedef int (*ent_raw)(void *,uint64_t *);
typedef struct {
    ent_raw raw;
    void *ctx;
    unsigned source, retries, status;
    uint64_t last, counter, samples, empty;
    unsigned have_last, apt_count, apt_seen;
    uint8_t apt_reference;
} ent_state;

/* Use a caller-supplied source (tests). Runs the startup test. */
unsigned ent_init(ent_state *,ent_raw,void *,unsigned source,unsigned retries);
/* Choose RDSEED, then RDRAND, by CPUID, and run the startup test. A CPU
   with neither leaves the state at ENT_NONE and ENT_UNAVAILABLE. */
unsigned ent_detect(ent_state *);
/* The selection rule behind ent_detect, with the instructions supplied so
   it can be tested. Either source may be null. A preferred source that is
   merely empty throughout startup (RDSEED under contention) falls back to
   the second; one that fails a health test does not, because on current
   processors both instructions draw from the same hardware. */
typedef struct { ent_raw raw; void *ctx; unsigned source, retries; } ent_candidate;
unsigned ent_select(ent_state *,const ent_candidate *preferred,const ent_candidate *fallback);
/* Fill n bytes. Returns ENT_OK, or the reason nothing usable was produced.
   On failure the whole buffer is zeroed; partial output is never kept. */
unsigned ent_fill(ent_state *,void *,size_t);
const char *ent_source_name(unsigned);
const char *ent_status_name(unsigned);
/* Adapter for efs_set_entropy: ctx is an ent_state. */
int ent_efs(void *,uint8_t [16]);
#endif
