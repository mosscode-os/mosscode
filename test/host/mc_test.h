/* Minimal test helpers for host unit tests. */
#pragma once

#include <stdio.h>
#include <string.h>

extern int mc_test_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
            mc_test_failures++;                                              \
        }                                                                    \
    } while (0)

#define CHECK_EQ(a, b)                                                       \
    do {                                                                     \
        long long a_ = (long long)(a), b_ = (long long)(b);                  \
        if (a_ != b_) {                                                      \
            fprintf(stderr, "%s:%d: %s == %s failed (%lld != %lld)\n", __FILE__, __LINE__, #a, #b, a_, b_); \
            mc_test_failures++;                                              \
        }                                                                    \
    } while (0)

#define CHECK_STR(a, b)                                                      \
    do {                                                                     \
        const char *a_ = (a), *b_ = (b);                                     \
        if (!a_ || !b_ || strcmp(a_, b_) != 0) {                             \
            fprintf(stderr, "%s:%d: \"%s\" == \"%s\" failed\n", __FILE__, __LINE__, a_ ? a_ : "(null)", b_ ? b_ : "(null)"); \
            mc_test_failures++;                                              \
        }                                                                    \
    } while (0)

#define RUN(fn)                      \
    do {                             \
        void fn(void);               \
        printf("- %s\n", #fn);       \
        fn();                        \
    } while (0)
