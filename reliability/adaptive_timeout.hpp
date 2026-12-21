#pragma once
#include "../telemetry/smoothed_rtt.hpp"
#include <cstdint>

class AdaptiveTimeout {
    telemetry::SmoothedRtt srtt_;
    double variationMs_ = 0;
public:
    void OnSample(double rttMs);
    // Правило Карна. ACK после повтора нельзя связать с конкретной попыткой.
    void OnAck(double elapsedMs, std::uint32_t attempts) {
        if (attempts == 1) OnSample(elapsedMs);
    }
    double RtoMs() const;
    std::uint64_t RtoUs() const;
    double SrttMs() const { return srtt_.value().value_or(0.0); }
    double RttVarMs() const { return variationMs_; }
};
