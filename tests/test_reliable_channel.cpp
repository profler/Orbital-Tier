#include "../reliability/reliable_channel.hpp"
#include "../reliability/adaptive_timeout.hpp"
#include "../server/world.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void close(double a, double b) { require(std::abs(a - b) < 1e-8, "wrong timer value"); }

void deadlines() {
    ReliableChannel link(3);
    const wire::Bytes raw{0x04, 0x00, 0x01};
    link.OnSent(1, raw, 0);
    require(link.CollectForRetransmission(50'000, 200'000).empty(), "early");
    auto due = link.CollectForRetransmission(250'000, 200'000);
    require(due.size() == 1 && due.front()->attempts == 2 && due.front()->rawBytes == raw &&
            due.front()->firstSentAtUs == 0 && due.front()->lastSentAtUs == 250'000, "retry 2");
    require(link.CollectForRetransmission(250'000, 200'000).empty(), "same tick");
    require(link.CollectForRetransmission(449'999, 200'000).empty(), "RTO minus one");
    due = link.CollectForRetransmission(450'000, 200'000);
    require(due.size() == 1 && due.front()->attempts == 3, "deadline");
    require(link.OnAckReceived(1) && !link.OnAckReceived(1), "duplicate ACK");
    require(link.CollectForRetransmission(900'000, 200'000).empty() && !link.FailedCount(),
            "timer after ACK");
}

void failures() {
    ReliableChannel link(2);
    link.OnSent(7, {}, 0);
    require(link.CollectForRetransmission(300'000, 200'000).size() == 1, "second attempt");
    require(link.CollectForRetransmission(600'000, 200'000).empty(), "third attempt");
    require(link.FailedCount() == 1 && link.PendingCount() == 0 && link.Failed().front() == 7,
            "final failure");
    require(!link.OnAckReceived(7) && !link.OnAckReceived(99), "late/unknown ACK");
    require(link.CollectForRetransmission(800'000, 200'000).empty() && link.FailedCount() == 1,
            "counted failure twice");
    ReliableChannel single(1);
    single.OnSent(8, {}, 1);
    require(single.CollectForRetransmission(2, 1).empty() && single.FailedCount() == 1,
            "maxAttempts includes first send");
    bool caught = false;
    try { ReliableChannel invalid(0); } catch (const std::invalid_argument&) { caught = true; }
    require(caught, "zero attempts");
}

void independentPackets() {
    ReliableChannel link;
    link.OnSent(65535, {1}, 500);
    link.OnSent(0, {2}, 550);
    bool caught = false;
    try { link.OnSent(0, {9}, 560); } catch (const std::logic_error&) { caught = true; }
    require(caught && link.PendingCount() == 2, "overwritten active sequence");
    require(link.CollectForRetransmission(20, 100).empty(), "clock moved backwards");
    auto due = link.CollectForRetransmission(600, 100);
    require(due.size() == 1 && due.front()->sequence == 65535, "staggered deadlines");
    require(link.OnAckReceived(65535), "ack before wrap");
    due = link.CollectForRetransmission(650, 100);
    require(due.size() == 1 && due.front()->rawBytes == wire::Bytes{2}, "changed bytes");
    require(link.OnAckReceived(0), "zero sequence");
    link.OnSent(0, {3}, 680);
    require(link.OnAckReceived(0), "reusing a completed sequence");
}

void adaptiveTimer() {
    AdaptiveTimeout t;
    close(t.RtoMs(), 1000);
    t.OnSample(100);
    close(t.SrttMs(), 100); close(t.RttVarMs(), 50); close(t.RtoMs(), 300);
    t.OnAck(140, 1);
    close(t.SrttMs(), 105); close(t.RttVarMs(), 47.5); close(t.RtoMs(), 295);
    t.OnAck(1800, 2);
    close(t.SrttMs(), 105); close(t.RttVarMs(), 47.5);
    require(t.RtoUs() == 295'000, "microsecond conversion or Karn rule");
    AdaptiveTimeout lo, hi;
    lo.OnSample(0); hi.OnSample(4000);
    close(lo.RtoMs(), 100); close(hi.RtoMs(), 3000);
    for (double bad : {-1.0, std::numeric_limits<double>::quiet_NaN()}) {
        bool caught = false;
        try { t.OnSample(bad); } catch (const std::invalid_argument&) { caught = true; }
        require(caught, "invalid sample");
    }
}

void window() {
    using namespace wire;
    GameWorld world;
    const auto now = Clock::now();
    const auto login = auth({"pilot1", "pulse1"});
    const Packet shot{PacketType::SHOOT, 65535, {1}};
    world.process("a", {PacketType::AUTH, 65533, login}, now);
    world.process("a", {PacketType::MOVEMENT, 65534, movement({2,1,0})}, now);
    auto original = world.process("a", shot, now);
    bool replay = false;
    auto after = world.process("a", {PacketType::SHOOT, 0, {1}}, now);
    require(readState(after.payload)->shots == 2, "second shot lost");
    auto copy = world.process("a", shot, now, &replay);
    require(replay && copy.payload == original.payload, "repeated after wrap");
    auto next = world.process("a", {PacketType::SHOOT, 62, {1}}, now);
    require(readState(next.payload)->shots == 3 && readState(next.payload)->personalScore == 6,
            "duplicate effect");
    world.process("a", shot, now, &replay);
    require(replay, "edge of 64-wide window");
    world.process("a", {PacketType::SHOOT, 63, {1}}, now);
    auto old = world.process("a", shot, now, &replay);
    require(!replay && old.type == PacketType::ERROR_REPLY && old.payload[0] == 4,
            "evicted number accepted");
    const auto later = now + std::chrono::seconds(31);
    require(world.process("a", shot, later).payload[0] == 2, "expired session");
    world.process("a", {PacketType::AUTH, 65534, login}, later);
    auto fresh = world.process("a", shot, later, &replay);
    require(!replay && readState(fresh.payload)->shots == 5, "old window survived re-login");
}
} // namespace

int main() try {
    deadlines(); failures(); independentPackets(); adaptiveTimer(); window();
    std::cout << "OK reliability: deadlines, limits, parallel requests, ACK, Karn, RTO, session window\n";
} catch (const std::exception& e) {
    std::cerr << "FAIL reliability: " << e.what() << '\n';
    return 1;
}
