.option norvc
.section .text
.global root_stub
root_stub:
    csrr t0,mimpid
    bnez t0,1f
    li t0,0x002c4400
1:
    srli t1,t0,14
    andi t1,t1,3
    li t2,8192
    sll t2,t2,t1
    li t1,0x80000000
    add t2,t2,t1
    srli t0,t0,16
    andi t0,t0,1
    li t3,32
    sll t3,t3,t0
2:
    csrw 0x5c4,t1
    add t1,t1,t3
    bltu t1,t2,2b
    csrw 0x802,zero
    fence iorw,iorw
    lui a5,0x133a1
    ret
