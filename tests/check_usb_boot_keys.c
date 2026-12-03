#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "usb_boot_keys.h"

static struct { uint16_t key; int down; } events[32];
static unsigned count;
static void record(void *arg,uint16_t key,int down) {
    (void)arg;
    assert(count<sizeof(events)/sizeof(*events));
    events[count].key=key; events[count++].down=down;
}
static void keys(void) {
    usb_boot_keys state={0};
    uint8_t r[]={2,0,4,0,4,0,0,0};
    assert(usb_boot_update(&state,r,record,0) && count==2);
    assert(events[0].key==0x2a && events[0].down && events[1].key==0x1e && events[1].down);
    assert(usb_boot_update(&state,r,record,0) && count==2);
    r[2]=1;
    assert(!usb_boot_update(&state,r,record,0) && count==2);
    r[0]=0; r[2]=0x52; r[4]=0;
    assert(usb_boot_update(&state,r,record,0) && count==5);
    assert(events[2].key==0x1e && !events[2].down && events[3].key==0x2a && !events[3].down);
    assert(events[4].key==0x148 && events[4].down);
    memset(r,0,sizeof(r));
    assert(usb_boot_update(&state,r,record,0) && count==6 && events[5].key==0x148 && !events[5].down);
}
static void descriptors(void) {
    const uint8_t good[]={
        9,2,34,0,1,1,0,0x80,50,
        9,4,0,0,1,3,1,1,0,
        9,0x21,0x11,1,0,1,0x22,63,0,
        7,5,0x81,3,8,0,10
    };
    usb_boot_ep ep;
    assert(usb_boot_recipe(good,sizeof(good),2,&ep));
    assert(ep.config==1 && !ep.iface && ep.address==0x81 && ep.packet==8 && ep.interval==6);
    for(unsigned n=0;n<sizeof(good);n++) assert(!usb_boot_recipe(good,n,2,&ep));
    const unsigned off[]={9,13,16,24,27,29,30,31,33};
    const uint8_t val[]={0,2,2,0,1,0x01,2,9,0};
    for(unsigned i=0;i<sizeof(off)/sizeof(*off);i++) {
        uint8_t bad[sizeof(good)];
        memcpy(bad,good,sizeof(bad)); bad[off[i]]=val[i];
        assert(!usb_boot_recipe(bad,sizeof(bad),2,&ep));
    }
}
int main(void) {
    keys();
    descriptors();
    puts("USB boot keyboard host: report transitions, rollover refusal and malformed descriptors PASS");
    return 0;
}
