#pragma once

#include "smoothed_rtt.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace telemetry {

inline constexpr std::uint64_t timeoutUs = 1'000'000;

struct Event {
    std::uint16_t sequence;
    std::size_t sample;
    std::uint64_t sentUs;
    std::string status;
    std::optional<double> rttMs{}, srttMs{};
};

struct Summary {
    std::size_t sent = 0, received = 0, timeouts = 0;
    std::size_t late = 0, duplicates = 0, unknown = 0;
    std::optional<double> minMs, maxMs, meanMs, medianMs;
    std::optional<double> srttMs, jitterMs, lossPercent;
};

// Один экземпляр на серию. Все метки времени передаёт вызывающая сторона.
class Telemetry {
    enum class Status { Pending, Received, TimedOut, Late };

    struct Flight {
        std::uint16_t sequence;
        std::uint64_t sentUs;
        std::size_t sample;
        std::string experimentId;
        Status status = Status::Pending;
        unsigned attempts = 1;

        Event event(const char* label) const { return {sequence, sample, sentUs, label}; }
    };

    std::string experimentId_;
    std::size_t capacity_;
    std::vector<Flight> inFlight_;
    std::vector<double> rtts_;  // Только успешные пробы в порядке приёма.
    Summary stats_;
    SmoothedRtt srtt_;

    auto findSequence(std::uint16_t sequence) {
        return std::find_if(inFlight_.begin(), inFlight_.end(),
                            [sequence](const Flight& f) { return f.sequence == sequence; });
    }

    Event markTimeout(Flight& f) {
        f.status = Status::TimedOut;
        ++stats_.timeouts;
        return f.event("timeout");
    }

    Event receive(Flight& f, std::uint64_t elapsedUs) {
        f.status = Status::Received;
        const double rtt = static_cast<double>(elapsedUs) / 1000.0;
        stats_.srttMs = srtt_.update(rtt);
        rtts_.push_back(rtt);
        ++stats_.received;
        return {f.sequence, f.sample, f.sentUs, "received", rtt, stats_.srttMs};
    }

public:
    explicit Telemetry(std::string experimentId, std::size_t capacity = 64)
        : experimentId_(std::move(experimentId)), capacity_(capacity) {}

    bool onPingSent(std::uint16_t sequence, std::uint64_t sendUs) {
        auto it = findSequence(sequence);
        if (it != inFlight_.end()) {
            // После оборота номера старая метка не должна совпадать с новой.
            if (it->status == Status::Pending || sendUs <= it->sentUs) return false;
        } else if (inFlight_.size() == capacity_) {
            // Записи упорядочены по отправке. Активные запросы не вытесняем.
            it = std::find_if(inFlight_.begin(), inFlight_.end(),
                              [](const Flight& f) { return f.status != Status::Pending; });
            if (it == inFlight_.end()) return false;
        }
        if (it != inFlight_.end()) inFlight_.erase(it);
        inFlight_.push_back({sequence, sendUs, stats_.sent + 1, experimentId_});
        ++stats_.sent;
        return true;
    }

    std::vector<Event> onPong(std::uint16_t sequence, std::uint64_t echoedSendUs,
                              std::uint64_t nowUs) {
        auto it = findSequence(sequence);
        if (it == inFlight_.end() || echoedSendUs != it->sentUs || nowUs < it->sentUs) {
            ++stats_.unknown;
            return {{sequence, 0, echoedSendUs, "unknown_response"}};
        }

        Flight& f = *it;
        const auto elapsedUs = nowUs - f.sentUs;
        std::vector<Event> events;
        if (f.status == Status::Pending) {
            if (elapsedUs <= timeoutUs) return {receive(f, elapsedUs)};
            // Ответ мог прийти до очередного вызова expire().
            events.push_back(markTimeout(f));
        }
        if (f.status == Status::TimedOut) {
            f.status = Status::Late;
            ++stats_.late;
            events.push_back(f.event("late_response"));
        } else {
            ++stats_.duplicates;
            events.push_back(f.event("duplicate_response"));
        }
        return events;
    }

    std::vector<Event> expire(std::uint64_t nowUs) {
        std::vector<Event> events;
        for (auto& f : inFlight_) {
            if (f.status == Status::Pending && nowUs >= f.sentUs && nowUs - f.sentUs > timeoutUs)
                events.push_back(markTimeout(f));
        }
        return events;
    }

    std::size_t pending() const { return stats_.sent - stats_.received - stats_.timeouts; }

    Summary summary() const {
        Summary out = stats_;
        if (out.sent) out.lossPercent = 100.0 * out.timeouts / out.sent;
        const auto n = rtts_.size();
        if (!n) return out;

        out.meanMs = std::accumulate(rtts_.begin(), rtts_.end(), 0.0) / n;
        double delta = 0;
        for (std::size_t i = 1; i < n; ++i) delta += std::abs(rtts_[i] - rtts_[i - 1]);
        out.jitterMs = n > 1 ? delta / (n - 1) : 0.0;

        auto sorted = rtts_;  // Сортировка копии сохраняет порядок для джиттера.
        std::sort(sorted.begin(), sorted.end());
        out.minMs = sorted.front();
        out.maxMs = sorted.back();
        out.medianMs = (sorted[(n - 1) / 2] + sorted[n / 2]) / 2.0;
        return out;
    }
};

} // namespace telemetry
