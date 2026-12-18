#include "gir/gir_common.h"

#include <stdio.h>
#include <stdlib.h>

void
gir_assert_fail(const char *condition, const char *file, i32 line) {
    fprintf(stderr, "gir: assertion failed: %s (%s:%d)\n", condition, file, line);
    abort();
}
