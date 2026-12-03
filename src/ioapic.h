#ifndef EIDOLON_IOAPIC_H
#define EIDOLON_IOAPIC_H
#include <stdint.h>

/* I/O APIC redirection for ISA interrupts (F1, first step): physical
 * destination, fixed delivery. MPS INTI flags from the MADT decide polarity
 * and trigger; 0 (bus default) means edge and active high for ISA. */
enum { IOAPIC_MASKED=UINT32_C(1)<<16, IOAPIC_MAX_ROUTES=(0x100-0x10)/2 };
/* The 64-bit redirection entry, or 0 for flags the ISA bus cannot mean
   (the reserved polarity or trigger value 2). */
uint64_t ioapic_entry(uint8_t vector,uint16_t flags,uint8_t apic_id);
/* Whether the kernel may route this ISA input: only edge-triggered ones,
   because its idle wake acknowledges without draining the device. */
static inline int ioapic_isa_routable(uint16_t flags) { return ((flags>>2)&3)!=3 && ((flags>>2)&3)!=2; }
/* Register access through a mapped window (IOREGSEL at 0, IOWIN at 0x10). */
uint32_t ioapic_read(volatile uint32_t *base,uint8_t reg);
void ioapic_write(volatile uint32_t *base,uint8_t reg,uint32_t value);
/* Number of redirection entries, from the version register. */
unsigned ioapic_entries(volatile uint32_t *base);
/* Write one entry (masked first, high then low). Returns 0 if the GSI is
   not this I/O APIC's. */
int ioapic_route(volatile uint32_t *base,uint32_t gsi_base,uint32_t gsi,uint64_t entry);
#endif
