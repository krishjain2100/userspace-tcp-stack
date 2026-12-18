#pragma once
#include <cstdio>

inline int checks_run = 0;
inline int checks_failed = 0;

inline void record_check(bool passed, const char* condition, const char* file, int line) {
    ++checks_run;
    if (passed) return;
    ++checks_failed;
    std::printf("FAIL %s:%d: %s\n", file, line, condition);
}

#define CHECK(condition) record_check((condition), #condition, __FILE__, __LINE__)

inline int test_result(const char* name) {
    std::printf("%s: %d checks, %d failed\n", name, checks_run, checks_failed);
    return checks_failed == 0 ? 0 : 1;
}
