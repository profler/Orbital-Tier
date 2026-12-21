#pragma once
#include <optional>

namespace telemetry {
// Одна формула SRTT для статистики ПР № 2 и таймера надёжного канала.
class SmoothedRtt {
    std::optional<double> value_;
public:
    double update(double ms) {
        value_ = value_ ? 0.875 * *value_ + 0.125 * ms : ms;
        return *value_;
    }
    std::optional<double> value() const { return value_; }
};
} // namespace telemetry
