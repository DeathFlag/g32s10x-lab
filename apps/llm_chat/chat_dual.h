#ifndef CHAT_DUAL_H
#define CHAT_DUAL_H
#include "chat_storage.h"
#ifndef CHAT_DUAL_PATH
#define CHAT_DUAL_PATH "/mscblk1p0/SMOL.DUL"
#endif
uint32_t chat_dual_crc32(uint32_t crc,const uint8_t *p,uint32_t n);
/* 1 selected, 0 absent, -1 invalid. Only called for the NAND-default Smol engine. */
int chat_dual_open(chat_storage *s,uint64_t nand_end);
#endif
