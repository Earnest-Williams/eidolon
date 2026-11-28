.section .rdata,"dr"
.globl b_first,b_first_end,b_next,b_next_end,b_bad,b_bad_end
#ifdef B_CLIENT
.globl gu_blob_start,gu_blob_end
gu_blob_start:
.incbin B_CLIENT
gu_blob_end:
#endif
b_first:
.incbin B_FIRST
b_first_end:
b_next:
.incbin B_NEXT
b_next_end:
b_bad:
.incbin B_BAD
b_bad_end:
