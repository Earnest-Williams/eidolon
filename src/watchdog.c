#include "watchdog.h"
#include <stdint.h>

/* Intel 6300ESB watchdog, only the dedicated Q35 reference slot. */
enum {
    ADDRESS = 0xcf8, DATA = 0xcfc,
    ID = 0x25ab8086u, SLOT = 7u,
    COMMAND = 4, BAR0 = 0x10, SETTINGS = 0x60, CONTROL = 0x68,
    MEM_ENABLE = 2, LOCK = 1, ENABLE = 2, FREE_RUN = 4,
    NO_FIRST_STAGE_INTERRUPT = 3,
    FIRST = 0, SECOND = 4, ACCESS = 12,
    TICKS = 1536
};

static inline void out32(uint16_t p, uint32_t v) {
    __asm__ volatile("outl %0,%1" : : "a"(v), "Nd"(p) : "memory");
}
static inline void out16(uint16_t p, uint16_t v) {
    __asm__ volatile("outw %0,%1" : : "a"(v), "Nd"(p) : "memory");
}
static inline void out8(uint16_t p, uint8_t v) {
    __asm__ volatile("outb %0,%1" : : "a"(v), "Nd"(p) : "memory");
}
static inline uint32_t in32(uint16_t p) {
    uint32_t v;
    __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p) : "memory");
    return v;
}
static inline uint8_t in8(uint16_t p) {
    uint8_t v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p) : "memory");
    return v;
}
static uint16_t select_cfg(unsigned reg) {
    out32(ADDRESS, UINT32_C(0x80000000) | (SLOT << 11) | (reg & ~3u));
    return (uint16_t)(DATA + (reg & 3u));
}
static void mmio8(uintptr_t base, unsigned reg, uint8_t v) {
    *(volatile uint8_t *)(base + reg) = v;
}
static void preload(uintptr_t base, unsigned reg) {
    mmio8(base, ACCESS, 0x80);
    mmio8(base, ACCESS, 0x86);
    *(volatile uint32_t *)(base + reg) = TICKS;
}
int watchdog_arm(void) {
    if (in32(select_cfg(0)) != ID) return 0;
    if (in8(select_cfg(CONTROL)) & (LOCK | ENABLE | FREE_RUN)) return 0;
    const uint32_t bar = in32(select_cfg(BAR0));
    if (!bar || bar == UINT32_MAX || (bar & 7u) || (bar & ~15u) < UINT32_C(0x80000000))
        return 0;
    const uint32_t command = in32(select_cfg(COMMAND));
    if (!(command & MEM_ENABLE)) out16(select_cfg(COMMAND), (uint16_t)(command | MEM_ENABLE));
    if (!(in32(select_cfg(COMMAND)) & MEM_ENABLE)) return 0;
    out16(select_cfg(SETTINGS), NO_FIRST_STAGE_INTERRUPT);
    preload(bar & ~15u, FIRST);
    preload(bar & ~15u, SECOND);
    /* Two 1536-count stages at the emulated 0.983-ms tick: about 3 s. */
    out8(select_cfg(CONTROL), ENABLE);
    return (in8(select_cfg(CONTROL)) & (LOCK | ENABLE | FREE_RUN)) == ENABLE;
}
int watchdog_disarm(void) {
    if (in32(select_cfg(0)) != ID ||
        (in8(select_cfg(CONTROL)) & (LOCK | ENABLE | FREE_RUN)) != ENABLE) return 0;
    out8(select_cfg(CONTROL), 0);
    return (in8(select_cfg(CONTROL)) & (LOCK | ENABLE | FREE_RUN)) == 0;
}
