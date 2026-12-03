#include "ioapic.h"

uint64_t ioapic_entry(uint8_t vector,uint16_t flags,uint8_t apic_id) {
    const unsigned polarity=flags&3, trigger=(flags>>2)&3;
    if(polarity==2 || trigger==2 || vector<32) return 0;
    uint64_t low=vector; /* fixed delivery, physical destination */
    if(polarity==3) low|=UINT64_C(1)<<13; /* active low */
    if(trigger==3) low|=UINT64_C(1)<<15;  /* level */
    return low|((uint64_t)apic_id<<56);
}

uint32_t ioapic_read(volatile uint32_t *base,uint8_t reg) {
    base[0]=reg;
    return base[4];
}
void ioapic_write(volatile uint32_t *base,uint8_t reg,uint32_t value) {
    base[0]=reg;
    base[4]=value;
}
unsigned ioapic_entries(volatile uint32_t *base) {
    return ((ioapic_read(base,1)>>16)&0xff)+1;
}
int ioapic_route(volatile uint32_t *base,uint32_t gsi_base,uint32_t gsi,uint64_t entry) {
    /* Redirection registers occupy indexes 0x10..0xff: at most 120 entries,
       although the version register can advertise up to 256. */
    if(gsi<gsi_base || gsi-gsi_base>=ioapic_entries(base) || gsi-gsi_base>=IOAPIC_MAX_ROUTES) return 0;
    const uint8_t reg=(uint8_t)(0x10+2*(gsi-gsi_base));
    ioapic_write(base,reg,IOAPIC_MASKED);
    ioapic_write(base,(uint8_t)(reg+1),(uint32_t)(entry>>32));
    ioapic_write(base,reg,(uint32_t)entry);
    return 1;
}
