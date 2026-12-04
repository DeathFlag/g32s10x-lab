.option norvc
.option norelax
.section .text
.global root_late
root_late:
    csrr t1,mimpid
    srli t2,t1,14
    andi t2,t2,3
    li t3,8192
    sll t3,t3,t2
    li t2,0x80000000
    add t3,t3,t2
    srli t1,t1,16
    andi t1,t1,1
    li t4,32
    sll t4,t4,t1
1:
    csrw 0x5c4,t2
    add t2,t2,t4
    bltu t2,t3,1b
    csrw 0x802,zero
    fence iorw,iorw
    fence.i
    lui a4,0x80000
    jr t0
