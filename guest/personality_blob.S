.section .rdata,"dr"
.globl gu_personality_blob,gu_personality_blob_end
gu_personality_blob:
.incbin GU_PERSONALITY_FILE
gu_personality_blob_end:
