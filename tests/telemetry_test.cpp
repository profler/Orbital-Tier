#include "../telemetry/telemetry.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using telemetry::Event;
using telemetry::Telemetry;

// Проверки работают и с -DNDEBUG.
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error( \
    std::string(__func__) + ":" + std::to_string(__LINE__) + " " #expr); } while (false)

bool near(std::optional<double> actual, double expected) {
    return actual && std::abs(*actual - expected) < 1e-9;
}

Event one(const std::vector<Event>& events, const std::string& status) {
    CHECK(events.size() == 1);
    const auto& e = events.front();
    CHECK(e.status == status);
    if (status != "received") CHECK(!e.rttMs && !e.srttMs);
    return e;
}

void emptyAndLost() {
    Telemetry t("empty");
    const auto empty = t.summary();
    CHECK(!empty.lossPercent && !empty.srttMs && !empty.medianMs && !empty.jitterMs);
    CHECK(!Telemetry("disabled", 0).onPingSent(1, 0));
    CHECK(t.onPingSent(1, 100));
    CHECK(t.onPingSent(2, 200));
    CHECK(t.expire(0).empty());  // Не допускаем переполнения при вычитании.
    const auto expired = t.expire(1'000'201);
    CHECK(expired.size() == 2 && expired[0].sample == 1 && expired[1].sample == 2);
    CHECK(t.pending() == 0 && t.expire(2'000'000).empty());
    const auto s = t.summary();
    CHECK(s.sent == 2 && s.received == 0 && s.timeouts == 2 && near(s.lossPercent, 100));
    CHECK(!s.minMs && !s.maxMs && !s.meanMs && !s.medianMs && !s.srttMs && !s.jitterMs);
}

void reorderedMeasurements() {
    Telemetry t("reordered");
    CHECK(t.onPingSent(1, 0));
    CHECK(t.onPingSent(2, 5'000));
    CHECK(t.onPingSent(3, 10'000));
    CHECK(t.onPingSent(4, 15'000));
    // В порядке получения RTT равны 10, 30, 20, 80 мс.
    auto e = one(t.onPong(2, 5'000, 15'000), "received");
    CHECK(e.sequence == 2 && e.sample == 2 && e.sentUs == 5'000);
    CHECK(near(e.rttMs, 10) && near(e.srttMs, 10) && near(t.summary().jitterMs, 0));
    e = one(t.onPong(1, 0, 30'000), "received");
    CHECK(near(e.srttMs, 12.5));
    one(t.onPong(1, 0, 31'000), "duplicate_response");
    e = one(t.onPong(4, 15'000, 35'000), "received");
    CHECK(near(e.srttMs, 13.4375) && near(t.summary().medianMs, 20));
    CHECK(near(t.summary().jitterMs, 15));
    one(t.onPong(3, 10'000, 90'000), "received");
    const auto s = t.summary();
    CHECK(s.sent == 4 && s.received == 4 && t.pending() == 0 && s.duplicates == 1);
    CHECK(near(s.minMs, 10) && near(s.maxMs, 80) && near(s.lossPercent, 0));
    CHECK(near(s.meanMs, 35) && near(s.medianMs, 25));
    CHECK(near(s.srttMs, 21.7578125) && near(s.jitterMs, 30));
}

void exactDeadline() {
    Telemetry t("deadline");
    const auto end = std::numeric_limits<std::uint64_t>::max();
    CHECK(t.onPingSent(11, end - 1'000'000));
    CHECK(t.expire(end).empty());
    auto e = one(t.onPong(11, end - 1'000'000, end), "received");
    CHECK(near(e.rttMs, 1000));
    one(t.onPong(11, end - 1'000'000, end), "duplicate_response");
    CHECK(t.summary().timeouts == 0);
}

void diagnostics() {
    Telemetry t("mixed");
    CHECK(t.onPingSent(1, 0));
    CHECK(t.onPingSent(2, 100));
    CHECK(t.onPingSent(3, 200));
    const auto unknown = one(t.onPong(55, 66, 300), "unknown_response");
    CHECK(unknown.sample == 0 && unknown.sequence == 55 && unknown.sentUs == 66);
    one(t.onPong(2, 101, 320), "unknown_response");
    CHECK(t.pending() == 3);
    one(t.onPong(1, 0, 1'375), "received");
    const auto timeout = one(t.expire(1'000'101), "timeout");
    CHECK(timeout.sample == 2 && timeout.sequence == 2 && timeout.sentUs == 100);
    one(t.onPong(2, 100, 1'000'150), "late_response");
    one(t.onPong(2, 100, 1'000'160), "duplicate_response");
    // Просроченный PONG до вызова expire() даёт те же два события.
    const auto pair = t.onPong(3, 200, 1'000'201);
    CHECK(pair.size() == 2 && pair[0].status == "timeout" && pair[1].status == "late_response");
    CHECK(pair[0].sample == 3 && pair[1].sample == 3 && !pair[0].rttMs && !pair[1].srttMs);
    one(t.onPong(3, 200, 1'000'202), "duplicate_response");
    CHECK(t.expire(2'000'000).empty());
    const auto s = t.summary();
    CHECK(s.sent == 3 && s.received == 1 && s.timeouts == 2 && t.pending() == 0);
    CHECK(s.late == 2 && s.duplicates == 2 && s.unknown == 2);
    CHECK(near(s.lossPercent, 200.0 / 3) && near(s.meanMs, 1.375) && near(s.srttMs, 1.375));
}

void capacityAndWraparound() {
    Telemetry t("wrap", 2);
    CHECK(t.onPingSent(65535, 40) && t.onPingSent(0, 50));
    CHECK(!t.onPingSent(0, 60) && !t.onPingSent(1, 60));
    one(t.onPong(0, 50, 90), "received");
    CHECK(t.onPingSent(1, 100));  // Вытеснен 0, активный 65535 сохранён.
    one(t.onPong(0, 50, 110), "unknown_response");
    one(t.onPong(65535, 40, 120), "received");
    CHECK(!t.onPingSent(65535, 40) && t.onPingSent(65535, 130));
    one(t.onPong(65535, 40, 140), "unknown_response");
    CHECK(t.pending() == 2);
    const auto e = one(t.onPong(65535, 130, 150), "received");
    CHECK(e.sample == 4 && near(e.rttMs, 0.020));
    one(t.onPong(1, 100, 160), "received");
    CHECK(t.summary().sent == 4 && t.summary().received == 4);
    Telemetry next("new");
    one(next.onPong(1, 100, 170), "unknown_response");
    CHECK(next.onPingSent(1, 180));
    one(next.onPong(1, 180, 179), "unknown_response");
    CHECK(near(one(next.onPong(1, 180, 180), "received").srttMs, 0));
}

int main() try {
    emptyAndLost();
    reorderedMeasurements();
    exactDeadline();
    diagnostics();
    capacityAndWraparound();
    std::cout << "OK telemetry: statistics, deadlines, diagnostics, capacity, wraparound\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL telemetry: " << e.what() << '\n';
    return 1;
}
