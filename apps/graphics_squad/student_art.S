#ifndef SKY_ART
#error "Missing external artwork path"
#endif
.section .rodata
.balign 64
.global squad_sky_pixels
squad_sky_pixels:
.incbin SKY_ART
#ifndef STUDENT_ART
#error "Missing external artwork path"
#endif
.balign 64
.global squad_student_lz4
.global squad_student_lz4_end
squad_student_lz4:
.incbin STUDENT_ART
squad_student_lz4_end:
.section .note.GNU-stack,"",@progbits
