#ifndef GARDEN_IMAGE_CLOCKS_H
#define GARDEN_IMAGE_CLOCKS_H

int garden_image_clock_bench(void (*log)(const char *));

int garden_image_clock_trial(unsigned profile,unsigned samples,void (*log)(const char *),
                             int (*run)(const char *,unsigned,unsigned,void (*)(const char *)));

#endif
