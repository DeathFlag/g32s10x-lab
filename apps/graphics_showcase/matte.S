    .section .rodata.showcase_matte,"a",@progbits
    .balign 64
    .globl showcase_matte
    .type showcase_matte,@object
showcase_matte:
    .incbin SHOWCASE_MATTE_PATH
    .size showcase_matte, . - showcase_matte
