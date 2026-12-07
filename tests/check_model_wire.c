#include <assert.h>
#include <string.h>
#include "../guest/model_wire.h"

int main(void) {
    const uint8_t golden[]={
        0x7e,0x02,0x01,0x08,0x07,0x06,0x05,0x04,0x03,0x02,0x01,0x03,0,0,0,
        0x7d,0x5e,0x7d,0x5d,0,0x84,0x86,0x1d,0x6d,0x7e
    };
    uint8_t storage[64], header[MW_HEADER];
    mw_reader reader;
    mw_frame frame;
    mw_reader_init(&reader,storage,sizeof(storage));
    assert(mw_header(header,MW_REQUEST,UINT64_C(0x0102030405060708),3));
    assert(!memcmp(header,golden+1,sizeof(header)));
    assert(!mw_header(header,MW_REFUSED,1,1));
    assert(!mw_header(header,MW_SUCCESS,0,0));
    assert(!mw_read(&reader,'?',&frame));
    for(size_t i=0;i<sizeof(golden);i++) {
        uint8_t value=golden[i];
        if(i==19) value^=1;
        assert(!mw_read(&reader,value,&frame));
    }
    for(size_t i=0;i<128;i++) assert(!mw_read(&reader,'a',&frame));
    assert(reader.invalid && reader.used==sizeof(storage));
    for(size_t i=0;i<sizeof(golden)-1;i++) assert(!mw_read(&reader,golden[i],&frame));
    assert(mw_read(&reader,golden[sizeof(golden)-1],&frame));
    assert(frame.kind==MW_REQUEST && frame.request==UINT64_C(0x0102030405060708));
    assert(frame.length==3 && !memcmp(frame.payload,"~}\0",3));
    return 0;
}
