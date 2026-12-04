#include "probe_acpi.h"

#define ACPI_20_GUID {0x8868e871,0xe4f1,0x11d3,{0xbc,0x22,0x00,0x80,0xc7,0x3c,0x88,0x81}}
static int bytes_equal(const uint8_t *a, const void *data, unsigned n) {
    const uint8_t *b = data;
    for (unsigned i=0; i<n; ++i) if (a[i]!=b[i]) return 0;
    return 1;
}
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}
static uintptr_t le64(const uint8_t *p) { return le32(p) | ((uint64_t)le32(p+4)<<32); }
static int checksum(const uint8_t *p, uint32_t n) {
    uint8_t sum=0;
    for (uint32_t i=0; i<n; ++i) sum+=p[i];
    return sum==0;
}
/* Firmware-owned table pointers supplied by UEFI, not addresses from disk. */
static uint32_t table_len(const uint8_t *p, const char *sig, uint32_t minimum) {
    if (!p || !bytes_equal(p,sig,4)) return 0;
    const uint32_t n=le32(p+4);
    return n>=minimum && n<=65536 && checksum(p,n) ? n : 0;
}

/* The one checksummed table with this signature reachable from the ACPI
   2.0 RSDP and XSDT, at least 'minimum' bytes long; null when absent,
   duplicated or invalid. */
static const uint8_t *acpi_table(const efi_system_table *st, const char *sig, uint32_t minimum) {
    static const efi_guid guid = ACPI_20_GUID;
    if (!st || !st->configuration_table || st->configuration_count>1024) return 0;
    const uint8_t *r=0;
    for (size_t i=0; i<st->configuration_count; ++i) {
        const efi_configuration_table *entry=st->configuration_table+i;
        if (!bytes_equal((const uint8_t *)&entry->guid,&guid,sizeof(guid))) continue;
        if (r || !entry->table) return 0;
        r=entry->table;
    }
    if (!r || !bytes_equal(r,"RSD PTR ",8) || r[15]<2 || !checksum(r,20)) return 0;
    const uint32_t rsdp_len=le32(r+20);
    if (rsdp_len<36 || rsdp_len>4096 || !checksum(r,rsdp_len)) return 0;
    const uint8_t *xsdt=(const uint8_t *)le64(r+24);
    const uint32_t length=table_len(xsdt,"XSDT",36);
    if (!length || (length-36)%8) return 0;
    const uint8_t *found=0;
    for (uint32_t i=36; i<length; i+=8) {
        const uint8_t *t=(const uint8_t *)le64(xsdt+i);
        if (!t || !bytes_equal(t,sig,4)) continue;
        if (found || !table_len(t,sig,minimum)) return 0;
        found=t;
    }
    return found;
}
static const uint8_t *acpi_fadt(const efi_system_table *st, uint32_t minimum) {
    return acpi_table(st,"FACP",minimum);
}

int probe_8042_advertised(const efi_system_table *st) {
    const uint8_t *fadt=acpi_fadt(st,111);
    /* IA-PC Boot Architecture Flags, offset 109 (FADT revision 2 and
       later). Bit 1 means 8042 present. */
    return fadt && fadt[8]>=2 && (fadt[109]&2)!=0;
}

int acpi_rtc_century(const efi_system_table *st) {
    /* CENTURY has been at offset 108 since ACPI 1.0. */
    const uint8_t *fadt=acpi_fadt(st,109);
    return fadt?fadt[108]:-1;
}

/* MADT: the local APIC address, the I/O APIC that covers the ISA
   interrupts, and the ISA interrupt source overrides. Refuse anything
   malformed: a bad entry length, an override for a non-ISA bus or source,
   two overrides for one source, or no I/O APIC. */
int acpi_irq_routing(const efi_system_table *st, eidolon_irq_routing *out) {
    eidolon_irq_routing r;
    for (unsigned i=0; i<sizeof(r); ++i) ((uint8_t *)&r)[i]=0;
    for (unsigned i=0; i<16; ++i) r.isa_gsi[i]=i; /* identity, edge, high */
    const uint8_t *m=acpi_table(st,"APIC",44);
    if (!m) return out->status=-1, 0;
    const uint32_t n=le32(m+4);
    r.lapic_base=le32(m+36);
    uint16_t seen=0;
    for (uint32_t at=44; at<n; ) {
        if (n-at<2) return out->status=0, 0;
        const uint8_t type=m[at], len=m[at+1];
        if (len<2 || len>n-at) return out->status=0, 0;
        const uint8_t *e=m+at;
        if (type==1) {
            if (len<12) return out->status=0, 0;
            const uint32_t base=le32(e+8);
            /* Keep the I/O APIC whose range starts lowest: GSI 0 on PCs. */
            if (!r.ioapic_count || base<r.ioapic_gsi_base) {
                r.ioapic_id=e[2]; r.ioapic_base=le32(e+4); r.ioapic_gsi_base=base;
            }
            ++r.ioapic_count;
        } else if (type==2) {
            if (len<10 || e[2]!=0 || e[3]>15 || (seen&(1u<<e[3]))) return out->status=0, 0;
            seen|=(uint16_t)(1u<<e[3]);
            r.isa_gsi[e[3]]=le32(e+4);
            r.isa_flags[e[3]]=(uint16_t)(e[8]|(e[9]<<8));
        }
        at+=len;
    }
    if (!r.ioapic_count || !r.ioapic_base) return out->status=0, 0;
    r.status=1;
    /* HPET: one table, its timer block in system memory space, 1 KiB
       aligned. Anything else leaves the base 0. */
    const uint8_t *h=acpi_table(st,"HPET",56);
    if (h && h[40]==0 && le64(h+44) && !(le64(h+44)&0x3ff)) r.hpet_base=le64(h+44);
    *out=r;
    return 1;
}

int acpi_processor_boot(const efi_system_table *st,eidolon_processor_boot *out) {
    *out=(eidolon_processor_boot){0};
    const uint8_t *m=acpi_table(st,"APIC",44);
    if(!m) return 0;
    eidolon_processor_boot result={0};
    result.lapic_base=le32(m+36);
    if(result.lapic_base!=UINT32_C(0xfee00000)) return 0;
    const uint32_t n=le32(m+4);
    for(uint32_t at=44;at<n;) {
        if(n-at<2) return 0;
        const uint8_t *e=m+at;
        const unsigned type=e[0], len=e[1];
        if(len<2 || len>n-at) return 0;
        if(type==0) {
            if(len!=8) return 0;
            if(le32(e+4)&1u) {
                if(result.count==EIDOLON_APIC_LIMIT) return 0;
                for(unsigned i=0;i<result.count;i++)
                    if(result.id[i]==e[3]) return 0;
                result.id[result.count++]=e[3];
            }
        } else if(type==9) {
            if(len!=16 || (le32(e+8)&1u)) return 0;
        } else if(type==5) {
            if(len!=12 || le64(e+4)!=result.lapic_base) return 0;
        }
        at+=len;
    }
    if(!result.count) return 0;
    *out=result;
    return 1;
}

int acpi_pci_ecam(const efi_system_table *st, eidolon_ecam *out) {
    enum { MCFG_ALLOC = 44, MCFG_ONE_END = 60 };
    *out = (eidolon_ecam){0};
    const uint8_t *m=acpi_table(st,"MCFG",MCFG_ONE_END);
    if (!m || m[8]!=1 || le32(m+4)!=MCFG_ONE_END ||
        le64(m+36) || m[MCFG_ALLOC+8] || m[MCFG_ALLOC+9] ||
        le32(m+MCFG_ALLOC+12)) return 0;
    const uint64_t base=le64(m+MCFG_ALLOC);
    const uint8_t first=m[MCFG_ALLOC+10], last=m[MCFG_ALLOC+11];
    /* Each bus uses exactly 1 MiB. Keep the whole interval under the
       supported 32-bit physical aperture, including its last page. */
    const uint64_t end_off=((uint64_t)last+1)<<20;
    if (!base || (base&0xfffff) || first>last ||
        base>(UINT64_C(1)<<32)-end_off) return 0;
    *out = (eidolon_ecam){.base=base,.first=first,.last=last};
    return 1;
}
