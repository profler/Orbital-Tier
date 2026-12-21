#include "adaptive_timeout.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

void AdaptiveTimeout::OnSample(double rttMs) {
    if (!std::isfinite(rttMs) || rttMs < 0) throw std::invalid_argument("Invalid RTT");
    const auto old = srtt_.value();
    variationMs_ = old ? 0.75 * variationMs_ + 0.25 * std::abs(*old - rttMs) : rttMs / 2.0;
    srtt_.update(rttMs);
}

double AdaptiveTimeout::RtoMs() const {
    if (!srtt_.value()) return 1000.0;
    return std::clamp(SrttMs() + 4.0 * variationMs_, 100.0, 3000.0);
}

std::uint64_t AdaptiveTimeout::RtoUs() const {
    return static_cast<std::uint64_t>(std::ceil(1000 * RtoMs()));
}
