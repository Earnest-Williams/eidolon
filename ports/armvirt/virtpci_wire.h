#ifndef AV_VIRTPCI_WIRE_H
#define AV_VIRTPCI_WIRE_H
#include <stdint.h>
#include "board_pci.h"
struct av_region { uint64_t address; uint32_t length; };
struct av_virtpci { struct av_region common,notify,isr,device; uint32_t multiplier; };
int av_virtpci_decode(const uint8_t cfg[256],unsigned kind,const struct av_pci_bar bars[6],
                      struct av_virtpci *out);
#endif
