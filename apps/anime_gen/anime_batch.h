#ifndef ANIME_BATCH_H
#define ANIME_BATCH_H
#include <stdint.h>

/* Shared by the G32 application and the small TNPU dispatcher. */
typedef struct {uint32_t parameter,workspace,completed;} AnBatchCall;
enum { AN_BATCH_SLOTS=2, AN_DEPTH_SLICES=4, AN_DEPTH_SUM_FOUR=0x104, AN_DEPTH_SEPARATE_FOUR=0x204 };
/* The third matrix argument enables the specialized input-reuse schedule. */
enum { AN_BATCH_RESIDENT_INPUT=0x400 };
typedef struct {
    uint32_t sum,scratch,words;
    AnBatchCall calls[AN_DEPTH_SLICES];
} AnDepthBatch;
_Static_assert(sizeof(AnDepthBatch)==60,"TNPU depth descriptor size");
_Static_assert(sizeof(AnBatchCall)==12,"TNPU batch descriptor size");
#endif
