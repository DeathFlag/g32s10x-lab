#ifndef CPR_TEST_CHECK_H
#define CPR_TEST_CHECK_H
#include <stdio.h>
#include <stdlib.h>
static unsigned checks;
#define CHECK(cond)                                                                                    \
    do {                                                                                               \
        checks++;                                                                                      \
        if (!(cond)) {                                                                                 \
            fprintf(stderr, "%s:%d: failed %s\n", __FILE__, __LINE__, #cond);                          \
            exit(1);                                                                                   \
        }                                                                                              \
    } while (0)
#endif
