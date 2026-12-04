#ifndef CHAT_PREFETCH_H
#define CHAT_PREFETCH_H
#include "chat_storage.h"
#include "spill.h"
int chat_prefetch_bind(chat_storage *,sp_prefetch_ops *);
void chat_prefetch_unbind(void);
#ifdef CHAT_REVIEW_SELFTEST
int chat_prefetch_running(void);
uint32_t chat_prefetch_jobs(void);
#endif
#endif
