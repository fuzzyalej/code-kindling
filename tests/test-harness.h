/* Minimal assertion harness for the libkindle-eink host tests. */
#ifndef TEST_HARNESS_H
#define TEST_HARNESS_H

#include <stdio.h>

static int th_failures;
static int th_checks;

#define CHECK(cond)                                                          \
    do {                                                                     \
        th_checks++;                                                         \
        if (!(cond)) {                                                       \
            th_failures++;                                                   \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #cond);                                                  \
        }                                                                    \
    } while (0)

#define CHECK_EQ_INT(a, b)                                                   \
    do {                                                                     \
        long long th_a = (long long)(a), th_b = (long long)(b);              \
        th_checks++;                                                         \
        if (th_a != th_b) {                                                  \
            th_failures++;                                                   \
            fprintf(stderr, "%s:%d: CHECK_EQ failed: %s == %s (%lld vs %lld)\n", \
                    __FILE__, __LINE__, #a, #b, th_a, th_b);                 \
        }                                                                    \
    } while (0)

#define RUN(fn)                                                              \
    do {                                                                     \
        int th_before = th_failures;                                         \
        fn();                                                                \
        printf("  %-48s %s\n", #fn, th_failures == th_before ? "ok" : "FAIL"); \
    } while (0)

#define TEST_SUMMARY(name)                                                   \
    (printf("%s: %d checks, %d failures\n", name, th_checks, th_failures),   \
     th_failures ? 1 : 0)

#endif
