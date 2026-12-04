.option norvc
.option norelax
.section .text
.global root_trampoline
root_trampoline:
    csrw 0x802,zero
    csrw 0x803,zero
    li t3,0x12200060
    lw t5,0(t3)
    li t4,0xffffe3ff
    and t5,t5,t4
    slli a0,a0,10
    li t4,0x1c00
    and a0,a0,t4
    or a0,a0,t5
    sw a0,0(t3)
    fence iorw,iorw

    csrr t0,mimpid
    bnez t0,1f
    li t0,0x002c4400
1:
    srli t1,t0,18
    andi t1,t1,7
    beqz t1,3f
    addi t1,t1,-1
    li t2,32768
    sll t2,t2,t1
    li t1,0x80000000
    add t2,t2,t1
    srli t0,t0,21
    andi t0,t0,1
    li t3,32
    sll t3,t3,t0
2:
    csrw 0x5c6,t1
    add t1,t1,t3
    bltu t1,t2,2b
3:
    csrw 0x802,zero
    csrw 0x803,zero
    fence iorw,iorw
    fence.i
    li a5,0x12200040
    lw a4,0(a5)
    not a1,a1
    and a1,a1,a4
    sw a1,0(a5)
    jr a2
.global root_trampoline_end
root_trampoline_end:
