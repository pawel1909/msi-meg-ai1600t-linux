/*
 * Minimal test harness independent of assert().
 *
 * The macros work the same with and without -DNDEBUG, report the file, line
 * and condition, and the test exits with code 1 at the first failure.
 */
#ifndef PSU_TEST_HARNESS_H
#define PSU_TEST_HARNESS_H

#include <stdio.h>
#include <stdlib.h>

#define TEST_CHECK(condition)                                              \
    do {                                                                   \
        if (!(condition)) {                                                \
            (void)fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, \
                          __LINE__, #condition);                           \
            exit(EXIT_FAILURE);                                            \
        }                                                                  \
    } while (0)

#endif
