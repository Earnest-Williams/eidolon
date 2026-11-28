#ifndef AV_BOARD_PCI_H
#define AV_BOARD_PCI_H
#include <stdint.h>
struct av_pci_bar { uint64_t address,size; };
uint32_t av_rd(uint64_t a,unsigned bytes);
void av_wr(uint64_t a,unsigned bytes,uint32_t v);
void av_fence(void);
uint64_t av_ticks(void);
uint64_t av_budget(void);
void av_dtag(const char *,uint64_t);
void av_dnum(uint64_t);
void av_dend(void);
int av_attach_virtpci(uint64_t cfg,unsigned kind,const struct av_pci_bar bars[6]);
int av_xhci(uint64_t cfg,uint64_t addr,uint64_t len);
void av_pci_trials(uint64_t cfg,uint64_t span,const uint8_t *ranges,unsigned size);
#endif
