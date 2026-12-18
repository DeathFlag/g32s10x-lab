#ifndef MOCK_IM_MMIO_H
#define MOCK_IM_MMIO_H

#include <stdint.h>

uintptr_t im_mmio_virt_to_phys(const void *address);

#endif
