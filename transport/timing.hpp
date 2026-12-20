#pragma once
#include <chrono>
#include <cstdint>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <timeapi.h>
#endif

namespace udp {
// Запрашиваем шаг системного таймера 1 мс на время опыта, не меняя часы RTT.
class TimerResolution {
#ifdef _WIN32
    bool requested = false;
#endif
public:
    explicit TimerResolution(bool enabled) {
#ifdef _WIN32
        requested = enabled && timeBeginPeriod(1) == TIMERR_NOERROR;
#else
        (void)enabled;
#endif
    }
    TimerResolution(const TimerResolution&) = delete;
    TimerResolution& operator=(const TimerResolution&) = delete;
    ~TimerResolution() {
#ifdef _WIN32
        if (requested) timeEndPeriod(1);
#endif
    }
};
inline uint64_t nowUs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<microseconds>(
            steady_clock::now().time_since_epoch()).count());
}

// Округление вверх не даёт циклу опроса занимать ядро в ожидании события.
inline int waitMs(uint64_t deadline, uint64_t now) {
    return deadline <= now ? 0 : static_cast<int>((deadline - now + 999) / 1000);
}
} // namespace udp
