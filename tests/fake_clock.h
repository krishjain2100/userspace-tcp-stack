#pragma once
// used with -include so the TCP code runs on simulated time
#include <chrono>
// these use the real steady_clock, so include them before the #define
#include <condition_variable>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <thread>

extern long long simulated_us;

namespace std {
namespace chrono {
struct fake_clock {
    using duration = microseconds;
    using rep = duration::rep;
    using period = duration::period;
    using time_point = std::chrono::time_point<fake_clock>;
    static constexpr bool is_steady = true;
    static time_point now() { return time_point(duration(simulated_us)); }
};
}
}
#define steady_clock fake_clock
