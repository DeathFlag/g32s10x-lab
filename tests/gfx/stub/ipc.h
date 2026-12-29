#pragma once
#include <stdint.h>
typedef int error_code_t;
enum {IM_OK=0,IM_ERR_INVALID_PARAM=-5,IM_ERR_BUSY=-2,IPC_MSG_MAX_PAYLOAD=256};
int ipc_init(void);
uint32_t sys_time_get_ms(void);
