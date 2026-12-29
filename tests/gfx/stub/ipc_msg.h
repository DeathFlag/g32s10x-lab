#pragma once
#include "ipc.h"
typedef int (*ipc_msg_handler_t)(uint32_t,const void *,uint32_t,void *);
int ipc_msg_register_handler(uint32_t,ipc_msg_handler_t,void *);
int ipc_msg_send_to_core(uint32_t,const void *,uint32_t);
