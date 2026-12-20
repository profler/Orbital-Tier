#pragma once
#include <chrono>
#include <cstdint>

namespace udp {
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
