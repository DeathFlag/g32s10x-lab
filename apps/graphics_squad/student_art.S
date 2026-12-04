#ifndef SKY_ART
#define SKY_ART "app/graphics_squad/assets/sky.rgb565"
#endif
.section .rodata
.balign 64
.global squad_sky_pixels
squad_sky_pixels:
.incbin SKY_ART
#ifndef STUDENT_ART
#define STUDENT_ART "app/graphics_squad/assets/sd-actors.lz4"
#endif
.balign 64
.global squad_student_lz4
.global squad_student_lz4_end
squad_student_lz4:
.incbin STUDENT_ART
squad_student_lz4_end:
.section .note.GNU-stack,"",@progbits
