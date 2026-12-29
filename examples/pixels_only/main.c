#include "graphics565_pixels.h"

int main(void)
{
    const uint16_t row[] = {0xf800, 0x07e0, 0x001f};
    uint16_t out[4] = {0, 0, 0, 123};
    graphics565_copy_pixels(out, row, 3);
    return out[0] != row[0] || out[1] != row[1] || out[2] != row[2] || out[3] != 123;
}
