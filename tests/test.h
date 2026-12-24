// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal unit-test harness: TEST(name) registers a test, RUN_TESTS() runs
// them all and returns non-zero if any assertion failed.
#ifndef BRJ_TEST_H
#define BRJ_TEST_H

#include <stdio.h>
#include <string.h>

typedef void (*test_fn_t)(void);

typedef struct test_case_s {
  const char *name;
  test_fn_t fn;
  int line;
} test_case_t;

#define TEST_MAX 256

static test_case_t test_cases[TEST_MAX];
static int test_count;
static int test_failed; // failures in the current test

// Keeps the tests in source order: link-time optimisation may run the
// constructors in any order.
static inline void test_register(const char *name, test_fn_t fn, int line) {
  if (test_count == TEST_MAX)
    return;
  int i = test_count++;
  for (; i > 0 && test_cases[i - 1].line > line; i--)
    test_cases[i] = test_cases[i - 1];
  test_cases[i] = (test_case_t){name, fn, line};
}

#define TEST(name)                                                         \
  static void test_##name(void);                                           \
  __attribute__((constructor)) static void test_register_##name(void) {    \
    test_register(#name, test_##name, __LINE__);                           \
  }                                                                        \
  static void test_##name(void)

#define TEST_FAIL_(...)                                                    \
  do {                                                                     \
    fprintf(stderr, "  %s:%d: ", __FILE__, __LINE__);                      \
    fprintf(stderr, __VA_ARGS__);                                          \
    fputc('\n', stderr);                                                   \
    test_failed++;                                                         \
    return;                                                                \
  } while (0)

#define ASSERT_TRUE(x)                                                     \
  do {                                                                     \
    if (!(x))                                                              \
      TEST_FAIL_("ASSERT_TRUE(%s) failed", #x);                            \
  } while (0)

#define ASSERT_EQ_INT(a, b)                                                \
  do {                                                                     \
    long long a_ = (long long)(a), b_ = (long long)(b);                    \
    if (a_ != b_)                                                          \
      TEST_FAIL_("ASSERT_EQ_INT(%s, %s): %lld != %lld", #a, #b, a_, b_);   \
  } while (0)

#define ASSERT_EQ_STR(a, b)                                                \
  do {                                                                     \
    const char *a_ = (a), *b_ = (b);                                       \
    if (!a_ || !b_ || strcmp(a_, b_) != 0)                                 \
      TEST_FAIL_("ASSERT_EQ_STR(%s, %s): \"%s\" != \"%s\"", #a, #b,        \
                 a_ ? a_ : "(null)", b_ ? b_ : "(null)");                  \
  } while (0)

#define RUN_TESTS()                                                        \
  int main(void) {                                                         \
    int failures = 0;                                                      \
    for (int i = 0; i < test_count; i++) {                                 \
      test_failed = 0;                                                     \
      test_cases[i].fn();                                                  \
      printf("%s %s\n", test_failed ? "FAIL" : "ok  ", test_cases[i].name); \
      if (test_failed)                                                     \
        failures++;                                                        \
    }                                                                      \
    printf("%d/%d passed\n", test_count - failures, test_count);          \
    return failures ? 1 : 0;                                               \
  }

#endif
