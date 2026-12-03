#include "pci_ecam.h"
#include "probe_acpi.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void put(uint8_t *p,uint64_t v,unsigned n) {
    for (unsigned i=0;i<n;++i) p[i]=(uint8_t)(v>>(i*8));
}

static void seal(uint8_t *p,unsigned n,unsigned at) {
    p[at]=0;
    for (unsigned i=0;i<n;++i) if (i!=at) p[at]-=p[i];
}

static void table_tests(void) {
    uint8_t rsdp[36]={0}, xsdt[52]={0}, mcfg[76]={0};
    const efi_configuration_table cfg={
        {0x8868e871,0xe4f1,0x11d3,{0xbc,0x22,0x00,0x80,0xc7,0x3c,0x88,0x81}},rsdp
    };
    efi_system_table st={.configuration_count=1,.configuration_table=&cfg};
    memcpy(rsdp,"RSD PTR ",8); rsdp[15]=2;
    put(rsdp+20,sizeof(rsdp),4); put(rsdp+24,(uintptr_t)xsdt,8);
    seal(rsdp,20,8); seal(rsdp,36,32);
    memcpy(xsdt,"XSDT",4); put(xsdt+4,44,4);
    put(xsdt+36,(uintptr_t)mcfg,8); seal(xsdt,44,9);
    memcpy(mcfg,"MCFG",4); put(mcfg+4,60,4); mcfg[8]=1;
    put(mcfg+44,0xe0000000,8); mcfg[54]=12; mcfg[55]=36;
    seal(mcfg,60,9);
    eidolon_ecam e={0};
    assert(acpi_pci_ecam(&st,&e) && e.base==0xe0000000 && e.first==12 && e.last==36);
    assert(pci_ecam_address(&e,(pci_address){12,1,2},0x100)==0xe0c0a100);
    assert(pci_ecam_address(&e,(pci_address){36,31,7},0xffc)==0xe24ffffc);
    assert(!pci_ecam_address(&e,(pci_address){11,1,2},0x100));
    assert(!pci_ecam_address(&e,(pci_address){37,1,2},0x100));
    assert(!pci_ecam_address(&e,(pci_address){12,32,0},0x100));
    assert(!pci_ecam_address(&e,(pci_address){12,0,8},0x100));
    assert(!pci_ecam_address(&e,(pci_address){12,0,0},0x102));
    assert(!pci_ecam_address(&e,(pci_address){12,0,0},0x1000));
    uint32_t witness=9;
    assert(!q35_pci_ecam_read32((pci_address){12,0,0},0x100,&witness) && witness==9);

    mcfg[9]^=1; assert(!acpi_pci_ecam(&st,&e) && !e.base);
    mcfg[9]^=1;
    xsdt[9]^=1; assert(!acpi_pci_ecam(&st,&e));
    xsdt[9]^=1;
    rsdp[32]^=1; assert(!acpi_pci_ecam(&st,&e));
    rsdp[32]^=1;
    put(xsdt+4,52,4); put(xsdt+44,(uintptr_t)mcfg,8); seal(xsdt,52,9);
    assert(!acpi_pci_ecam(&st,&e));
    put(xsdt+4,44,4); seal(xsdt,44,9);
    const unsigned reserved[]={36,52,53,56,57,58,59};
    for (unsigned i=0;i<sizeof(reserved)/sizeof(*reserved);++i) {
        mcfg[reserved[i]]=1; seal(mcfg,60,9);
        assert(!acpi_pci_ecam(&st,&e));
        mcfg[reserved[i]]=0; seal(mcfg,60,9);
    }
    mcfg[8]=0; seal(mcfg,60,9); assert(!acpi_pci_ecam(&st,&e));
    mcfg[8]=1;
    put(mcfg+4,59,4); seal(mcfg,59,9); assert(!acpi_pci_ecam(&st,&e));
    put(mcfg+4,sizeof(mcfg),4); seal(mcfg,sizeof(mcfg),9);
    assert(!acpi_pci_ecam(&st,&e)); /* More than one allocation is unsupported. */
    put(mcfg+4,60,4); mcfg[54]=37; seal(mcfg,60,9);
    assert(!acpi_pci_ecam(&st,&e));
    mcfg[54]=0; mcfg[55]=255; put(mcfg+44,0xf0000000,8); seal(mcfg,60,9);
    assert(acpi_pci_ecam(&st,&e));
    assert(pci_ecam_address(&e,(pci_address){255,31,7},0xffc)==0xfffffffc);
    put(mcfg+44,0xf0100000,8); seal(mcfg,60,9); assert(!acpi_pci_ecam(&st,&e));
    put(mcfg+44,0xe0000001,8); seal(mcfg,60,9); assert(!acpi_pci_ecam(&st,&e));
    put(mcfg+44,0,8); seal(mcfg,60,9); assert(!acpi_pci_ecam(&st,&e));
    put(mcfg+44,UINT64_MAX,8); seal(mcfg,60,9); assert(!acpi_pci_ecam(&st,&e));
    assert(!acpi_pci_ecam(NULL,&e)&&!e.base);
}
static void aperture_tests(void) {
    enum { MCH=0x29c08086 };
    const uint64_t base=UINT64_C(0xe0000000);
    /* UEFI commonly pads descriptors past the known 40-byte prefix. */
    uint8_t map[2][48]={{0}};
    put(map[0],7,4); put(map[0]+8,0x100000,8); put(map[0]+24,16,8);
    put(map[1],11,4); put(map[1]+8,base+(UINT64_C(12)<<20),8); put(map[1]+24,16,8);
    eidolon_handoff h={.memory_map=map,.map_bytes=sizeof(map),.descriptor_bytes=sizeof(map[0]),
        .descriptor_version=1,.ecam={.base=base,.first=12,.last=36}};
    assert(pci_ecam_usable(&h,MCH,base|1));
    assert(!pci_ecam_usable(&h,MCH,base));
    assert(!pci_ecam_usable(&h,MCH,(base+0x10000000)|1));
    assert(!pci_ecam_usable(&h,MCH,base|7));
    assert(!pci_ecam_usable(&h,MCH,base|9));
    assert(!pci_ecam_usable(&h,MCH,(UINT64_C(1)<<32)|base|1));
    assert(!pci_ecam_usable(&h,0x12345678,base|1));
    /* Short windows are explicitly outside this Q35 binding. */
    h.ecam.last=63;
    assert(!pci_ecam_usable(&h,MCH,base|3));
    assert(!pci_ecam_usable(&h,MCH,base|5));
    h.ecam.last=36;
    put(map[0]+8,base+(UINT64_C(12)<<20)-4096,8); put(map[0]+24,1,8);
    assert(pci_ecam_usable(&h,MCH,base|1)); /* RAM precisely before first covered bus. */
    put(map[0]+24,2,8); assert(!pci_ecam_usable(&h,MCH,base|1));
    put(map[0]+24,1,8);
    put(map[1],7,4); assert(!pci_ecam_usable(&h,MCH,base|1));
    put(map[1],0,4); assert(pci_ecam_usable(&h,MCH,base|1));
    put(map[1]+24,UINT64_MAX,8); assert(!pci_ecam_usable(&h,MCH,base|1));
    put(map[1]+24,1,8);
    h.map_bytes--; assert(!pci_ecam_usable(&h,MCH,base|1));
    h.map_bytes=sizeof(map); h.descriptor_bytes=24; assert(!pci_ecam_usable(&h,MCH,base|1));
}

static uint32_t config[64];
static unsigned config_reads;
static uint32_t fake_config(pci_address a, uint8_t at) {
    assert(a.bus==0 && a.slot==6 && a.function==0 && !(at&3));
    assert(++config_reads<=6);
    return config[at/4];
}

static void capability_tests(void) {
    pci_function root_port={.address={0,6,0},.header_type=1};
    config[4/4]=1u<<20;
    config[0x34/4]=0x43; /* Head rounds to 0x40. */
    config[0x40/4]=0xff01; /* Next rounds to 0xfc, still inside standard space. */
    config[0xfc/4]=0x0010; /* PCIe standard capability. */
    assert(pci_ecam_has_express(&root_port,fake_config) && config_reads==4);

    config_reads=0; config[0xfc/4]=0x4101; /* Misaligned links alias the same cycle. */
    assert(!pci_ecam_has_express(&root_port,fake_config) && config_reads==4);
    config_reads=0; config[0xfc/4]=0x3f01; /* Below valid capability space. */
    assert(!pci_ecam_has_express(&root_port,fake_config) && config_reads==4);
    config_reads=0; config[0x34/4]=0x3f; /* Invalid head must not be read. */
    assert(!pci_ecam_has_express(&root_port,fake_config) && config_reads==2);
    config_reads=0; config[4/4]=0;
    assert(!pci_ecam_has_express(&root_port,fake_config) && config_reads==1);
    root_port.header_type=2; config_reads=0;
    assert(!pci_ecam_has_express(&root_port,fake_config) && !config_reads);
}

int main(void) {
    table_tests();
    aperture_tests();
    capability_tests();
    puts("PCIe ECAM host: MCFG bounds, nonzero start bus, PCIEXBAR, RAM refusal and masked capability links PASS");
}
