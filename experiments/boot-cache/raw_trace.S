.option norvc
.option norelax
.section .text
.global trace_A
trace_A:
    li t3,65
    jal t4,trace_char
    .byte 1,17,6,206
    jr t0
.global trace_B
trace_B:
    li t3,66
    jal t4,trace_char
    .byte 29,113,145,103
    jr t0
.global trace_C
trace_C:
    li t3,67
    jal t4,trace_char
    .byte 57,113,6,222
    jr t0
.global trace_D
trace_D:
    li t3,68
    jal t4,trace_char
    .byte 65,17,6,198
    jr t0
.global trace_E
trace_E:
    li t3,69
    jal t4,trace_char
    .byte 65,17,6,198
    jr t0
.global trace_F
trace_F:
    li t3,70
    jal t4,trace_char
    .byte 49,113,6,223
    jr t0
trace_char:
    li t1,0x100c8000
1:  lw t2,20(t1)
    andi t2,t2,32
    beqz t2,1b
    li t2,60
    sw t2,0(t1)
2:  lw t2,20(t1)
    andi t2,t2,32
    beqz t2,2b
    sw t3,0(t1)
3:  lw t2,20(t1)
    andi t2,t2,32
    beqz t2,3b
    li t2,62
    sw t2,0(t1)
    jr t4
