#ifndef GIR_TEST_H
#define GIR_TEST_H

#include <stdio.h>

static int gir_test_failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);               \
            gir_test_failed = 1;                                                                   \
        }                                                                                          \
    } while (0)

#endif
