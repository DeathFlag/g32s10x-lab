#ifndef MOCK_IM_TIME_H
#define MOCK_IM_TIME_H

#include <stdint.h>

uint64_t sys_time_get_us(void);
void sys_time_delay_ms(uint32_t ms);

#endif
