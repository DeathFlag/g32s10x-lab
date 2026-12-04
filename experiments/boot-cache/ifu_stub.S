.option norvc
.option norelax
.section .text
.global root_stub
root_stub:
    addi sp,sp,-16
    sw ra,12(sp)
    li t0,0x12200fe0
    lw a1,0(t0)
    lui t1,0x40
    addi t1,t1,24
    or a2,a1,t1
    sw a2,0(t0)
    fence iorw,iorw
    la a0,cfcr_fmt
    li t0,0x12602d96
    jalr ra,t0,0
    lw ra,12(sp)
    addi sp,sp,16
    lui a5,0x133a1
    ret
cfcr_fmt:
    .asciz "IFU|CFCR|before=%x|after=%x\n"
