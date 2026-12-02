#include "probe_shell.h"
#include "probe_acpi.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void insert(probe_shell *s, const uint8_t *a, size_t count) {
    for (size_t i=0;i<count;++i) (void)probe_shell_feed(s,a[i]);
}
static void shell_tests(void) {
    probe_shell s={0};
    const uint8_t help[]={0x23,0xa3,0x12,0xe0,0x4b,0x26,0x30,0x0e,0x19};
    insert(&s,help,sizeof help);
    assert(!strcmp(s.line,"HELP"));
    assert(probe_shell_feed(&s,0x1c)==PS_HELP && !s.n && !s.line[0]);
    const uint8_t pause[]={0xe1,0x1d,0x45,0xe1,0x9d,0xc5};
    insert(&s,pause,sizeof pause);
    assert(probe_shell_feed(&s,0x1c)==PS_PROMPT);
    for (unsigned i=0;i<35;++i) (void)probe_shell_feed(&s,0x1e);
    assert(s.n==PROBE_LINE_CAP && s.line[s.n]==0 && s.overflow);
    assert(probe_shell_feed(&s,0x0e)==PS_NONE);
    assert(probe_shell_feed(&s,0x1c)==PS_TOO_LONG && !s.n && !s.overflow);
    insert(&s,help,sizeof help);
    assert(probe_shell_feed(&s,1)==PS_EDIT && !s.n);
    const uint8_t commands[][8]={{0x21,0x1e,0x2e,0x14,0x1f,0x1c},
        {0x2e,0x23,0x12,0x2e,0x25,0x1c},{0x2e,0x26,0x12,0x1e,0x13,0x1c},
        {0x19,0x1e,0x13,0x25,0x1c},{0x10,0x1c}};
    const probe_action expect[]={PS_FACTS,PS_CHECK,PS_CLEAR,PS_PARK,PS_UNKNOWN};
    for (unsigned i=0;i<sizeof expect/sizeof expect[0];++i) {
        probe_action a=PS_NONE;
        for(unsigned j=0;commands[i][j];++j) a=probe_shell_feed(&s,commands[i][j]);
        assert(a==expect[i] && s.n==0);
    }
}

static void put(uint8_t *p,uint64_t v,unsigned n) {
    for (unsigned i=0;i<n;++i) p[i]=(uint8_t)(v>>(8*i));
}
static void fix(uint8_t *p,unsigned n,unsigned offset) {
    p[offset]=0;
    for (unsigned i=0;i<n;++i) if (i!=offset) p[offset]-=p[i];
}
static void acpi_tests(void) {
    uint8_t rsdp[36]={0}, xsdt[52]={0}, fadt[111]={0};
    efi_configuration_table cfg[2]={{{0x8868e871,0xe4f1,0x11d3,{0xbc,0x22,0x00,0x80,0xc7,0x3c,0x88,0x81}},rsdp}};
    efi_system_table st={.configuration_count=1,.configuration_table=cfg};
    memcpy(rsdp,"RSD PTR ",8); rsdp[15]=2;
    put(rsdp+20,sizeof rsdp,4); put(rsdp+24,(uintptr_t)xsdt,8);
    fix(rsdp,20,8); fix(rsdp,36,32);
    memcpy(xsdt,"XSDT",4); put(xsdt+4,44,4); put(xsdt+36,(uintptr_t)fadt,8);
    fix(xsdt,44,9);
    memcpy(fadt,"FACP",4); put(fadt+4,sizeof fadt,4);
    fadt[8]=3; fadt[109]=2; fix(fadt,sizeof fadt,9);
    assert(probe_8042_advertised(&st));
    assert(acpi_rtc_century(&st)==0);           /* FADT: no century register */
    fadt[108]=0x32; fix(fadt,sizeof fadt,9);
    assert(acpi_rtc_century(&st)==0x32 && probe_8042_advertised(&st));
    fadt[8]=1; fix(fadt,sizeof fadt,9);           /* ACPI 1.0 FADT still has CENTURY */
    assert(acpi_rtc_century(&st)==0x32 && !probe_8042_advertised(&st));
    fadt[8]=3; fix(fadt,sizeof fadt,9);
    fadt[108]^=1; fadt[9]^=0;                     /* bad checksum */
    assert(acpi_rtc_century(&st)==-1);
    fadt[108]=0; fix(fadt,sizeof fadt,9);
    assert(acpi_rtc_century(NULL)==-1);
    fadt[109]=0; fix(fadt,sizeof fadt,9); assert(!probe_8042_advertised(&st));
    fadt[109]=2; assert(!probe_8042_advertised(&st)); /* bad FADT checksum */
    fix(fadt,sizeof fadt,9);
    put(fadt+4,110,4); fix(fadt,110,9); assert(!probe_8042_advertised(&st));
    put(fadt+4,sizeof fadt,4); fix(fadt,sizeof fadt,9);
    fadt[8]=1; fix(fadt,sizeof fadt,9); assert(!probe_8042_advertised(&st));
    fadt[8]=3; fix(fadt,sizeof fadt,9);
    assert(probe_8042_advertised(&st));
    cfg[1]=cfg[0]; st.configuration_count=2; assert(!probe_8042_advertised(&st));
    st.configuration_count=1;
    put(xsdt+4,52,4); put(xsdt+44,(uintptr_t)fadt,8); fix(xsdt,52,9);
    assert(!probe_8042_advertised(&st)); /* duplicate FADT */
    assert(acpi_rtc_century(&st)==-1);
    put(xsdt+4,44,4); fix(xsdt,44,9);
    rsdp[32]^=1; assert(!probe_8042_advertised(&st));
    rsdp[32]^=1; xsdt[9]^=1; assert(!probe_8042_advertised(&st));
    assert(!probe_8042_advertised(NULL));
}
static void madt_tests(void) {
    uint8_t rsdp[36]={0}, xsdt[44]={0}, madt[96]={0};
    efi_configuration_table cfg[1]={{{0x8868e871,0xe4f1,0x11d3,{0xbc,0x22,0x00,0x80,0xc7,0x3c,0x88,0x81}},rsdp}};
    efi_system_table st={.configuration_count=1,.configuration_table=cfg};
    eidolon_irq_routing r={0};
    memcpy(rsdp,"RSD PTR ",8); rsdp[15]=2;
    put(rsdp+20,sizeof rsdp,4); put(rsdp+24,(uintptr_t)xsdt,8);
    fix(rsdp,20,8); fix(rsdp,36,32);
    memcpy(xsdt,"XSDT",4); put(xsdt+4,44,4); put(xsdt+36,(uintptr_t)madt,8); fix(xsdt,44,9);
    /* Local APIC entry, one I/O APIC, and the usual QEMU IRQ0 -> GSI2 and
       level, active-high IRQ9 overrides. */
    memcpy(madt,"APIC",4); put(madt+36,0xfee00000,4);
    uint8_t *e=madt+44;
    e[0]=0; e[1]=8; e[2]=0; e[3]=0; put(e+4,1,4); e+=8;
    e[0]=1; e[1]=12; e[2]=7; put(e+4,0xfec00000,4); put(e+8,0,4); e+=12;
    e[0]=2; e[1]=10; e[2]=0; e[3]=0; put(e+4,2,4); put(e+8,0,2); e+=10;
    const unsigned good=(unsigned)(e-madt)+10;
    e[0]=2; e[1]=10; e[2]=0; e[3]=9; put(e+4,9,4); put(e+8,0xd,2);
    put(madt+4,good,4); fix(madt,good,9);
    assert(acpi_irq_routing(&st,&r) && r.status==1 && r.lapic_base==0xfee00000 &&
           r.ioapic_base==0xfec00000 && r.ioapic_id==7 && r.ioapic_count==1 &&
           r.isa_gsi[0]==2 && r.isa_gsi[1]==1 && r.isa_gsi[4]==4 && r.isa_flags[1]==0 &&
           r.isa_gsi[9]==9 && r.isa_flags[9]==0xd);
    /* A duplicate override for one source, a non-ISA bus, a source past 15,
       an entry running past the table, and no I/O APIC are all refused. */
    e[3]=0; fix(madt,good,9);
    assert(!acpi_irq_routing(&st,&r) && r.status==0);
    e[3]=9; e[2]=1; fix(madt,good,9);
    assert(!acpi_irq_routing(&st,&r) && r.status==0);
    e[2]=0; e[3]=16; fix(madt,good,9);
    assert(!acpi_irq_routing(&st,&r) && r.status==0);
    e[3]=9; e[1]=11; fix(madt,good,9);
    assert(!acpi_irq_routing(&st,&r) && r.status==0);
    e[1]=10; madt[44+8]=3; fix(madt,good,9);   /* the I/O APIC is now a type 3 entry */
    assert(!acpi_irq_routing(&st,&r) && r.status==0);
    madt[44+8]=1; fix(madt,good,9);
    assert(acpi_irq_routing(&st,&r));
    /* An HPET table in memory space is recorded; I/O space is not. */
    uint8_t xsdt2[52]={0}, hpet[56]={0};
    memcpy(xsdt2,"XSDT",4); put(xsdt2+4,52,4); put(xsdt2+36,(uintptr_t)madt,8);
    put(xsdt2+44,(uintptr_t)hpet,8); fix(xsdt2,52,9);
    put(rsdp+24,(uintptr_t)xsdt2,8); fix(rsdp,20,8); fix(rsdp,36,32);
    memcpy(hpet,"HPET",4); put(hpet+4,56,4); put(hpet+44,0xfed00000,8); fix(hpet,56,9);
    assert(acpi_irq_routing(&st,&r) && r.hpet_base==0xfed00000);
    hpet[40]=1; fix(hpet,56,9);
    assert(acpi_irq_routing(&st,&r) && r.hpet_base==0);
    hpet[40]=0; put(hpet+44,0xfed00010,8); fix(hpet,56,9);
    assert(acpi_irq_routing(&st,&r) && r.hpet_base==0);
    put(rsdp+24,(uintptr_t)xsdt,8); fix(rsdp,20,8); fix(rsdp,36,32);
    madt[50]^=1;                                 /* bad checksum: no MADT */
    assert(!acpi_irq_routing(&st,&r) && r.status==-1);
    madt[50]^=1;
    assert(!acpi_irq_routing(NULL,&r) && r.status==-1);
}
int main(void) {
    shell_tests(); acpi_tests(); madt_tests();
    puts("PASS: translated keyboard command handling and fail-closed ACPI 8042 discovery");
    puts("MADT: interrupt routing with overrides, malformed tables refused, HPET base PASS");
}
