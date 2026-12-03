#ifndef EIDOLON_OBJECT_CODEC_H
#define EIDOLON_OBJECT_CODEC_H
#include <stddef.h>
#include <stdint.h>
#define OC_IN UINT64_C(0x100220000)
#define OC_OUT UINT64_C(0x100240000)
enum { OC_ZERO=1, OC_LZ4=2, OC_FINISH=96, OC_MAX=65536, OC_ENCODED_MAX=OC_MAX+OC_MAX/255+16 };
enum { OC_OK, OC_FORMAT, OC_TIMER, OC_TRAP, OC_LENGTH, OC_MEMORY };
/* Caller provides a destination of exactly 'want' bytes. No bytes are
   released unless the isolated worker reports exactly that length. */
int gu_codec(unsigned,const uint8_t *,size_t,uint8_t *,size_t);
#endif
