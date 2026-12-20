#pragma once
#include "../protocol/protocol.hpp"
#include "../telemetry/telemetry.hpp"
#include "../transport/udp.hpp"
#include "../transport/timing.hpp"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>

namespace measurement {
struct Config {
    std::string id;
    std::string csvPath = "samples.csv";
    int count = 100;
    int intervalMs = 200;
};

class Journal {
    std::ofstream out;
    std::string experiment;
    uint64_t start;
public:
    Journal(const Config& cfg, uint64_t origin)
        : out(cfg.csvPath), experiment(cfg.id), start(origin) {
        if (!out) throw std::runtime_error("Cannot write " + cfg.csvPath);
        out << "experiment_id;sample;sequence;sent_at_ms;rtt_ms;srtt_ms;status;server_processing_ms\n";
        out << std::fixed;
    }

    void write(const std::vector<telemetry::Event>& events,
               std::optional<uint64_t> processingUs = std::nullopt) {
        for (const auto& e : events) {
            out << experiment << ';' << e.sample << ';' << e.sequence << ';';
            if (e.sample) out << std::setprecision(3) << (e.sentUs - start) / 1000.0;
            out << ';';
            if (e.rttMs) out << std::setprecision(3) << *e.rttMs;
            out << ';';
            if (e.srttMs) out << std::setprecision(6) << *e.srttMs;
            out << ';' << e.status << ';';
            if (processingUs && e.status != "timeout")
                out << std::setprecision(3) << *processingUs / 1000.0;
            out << std::endl;
            if (!out) throw std::runtime_error("CSV write failed");
            std::cout << experiment << " #" << e.sequence << ' ' << e.status;
            if (e.rttMs) std::cout << " RTT=" << *e.rttMs << " ms SRTT=" << *e.srttMs << " ms";
            std::cout << std::endl;
        }
    }
};

inline void report(const telemetry::Summary& s) {
    std::cout << "sent=" << s.sent << " received=" << s.received << " timeout=" << s.timeouts
              << " late=" << s.late << " duplicate=" << s.duplicates << " unknown=" << s.unknown;
    const auto value = [](const char* name, std::optional<double> x) {
        std::cout << ' ' << name << '=';
        if (x) std::cout << std::fixed << std::setprecision(6) << *x;
        else std::cout << "NA";
    };
    value("min_ms", s.minMs); value("max_ms", s.maxMs);
    value("mean_ms", s.meanMs); value("median_ms", s.medianMs);
    value("srtt_ms", s.srttMs); value("jitter_ms", s.jitterMs);
    value("loss_pct", s.lossPercent);
    std::cout << std::endl;
}

inline int run(const Config& cfg, const sockaddr_in& server) {
    if (cfg.id.empty() || cfg.id.size() > 48 || cfg.id.find_first_not_of(
            "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-") != std::string::npos)
        throw std::invalid_argument("Invalid experiment ID");
    if (cfg.intervalMs < 200 || cfg.intervalMs > 1000)
        throw std::invalid_argument("Measurement interval must be 200..1000 ms");

    udp::TimerResolution timer(true);
    udp::Socket socket;
    telemetry::Telemetry meter(cfg.id);
    const auto start = udp::nowUs();
    Journal csv(cfg, start);
    const uint64_t period = cfg.intervalMs * 1000ULL;
    uint64_t next = udp::nowUs(), finish = 0;
    int sent = 0;
    while (true) {
        auto now = udp::nowUs();
        csv.write(meter.expire(now));
        if (sent < cfg.count && now >= next) {
            const auto sequence = static_cast<uint16_t>(sent + 1);
            const auto stamp = udp::nowUs();
            if (!meter.onPingSent(sequence, stamp))
                throw std::runtime_error("No available inFlight slot");
            socket.send(server, wire::encode({wire::PacketType::PING, sequence, wire::ping(stamp)}));
            ++sent;
            next += period; // Период отсчитывается от расписания, без ожидания PONG.
            finish = stamp + telemetry::timeoutUs + 250000; // Окно для запоздалых пакетов.
        }
        now = udp::nowUs();
        if (sent == cfg.count && now >= finish) break;
        const auto due = sent < cfg.count ? next : finish;
        auto incoming = socket.receive(std::min(25, udp::waitMs(due, now)));
        const auto received = udp::nowUs();
        if (!incoming) continue;
        if (incoming->peer.sin_addr.s_addr != server.sin_addr.s_addr ||
            incoming->peer.sin_port != server.sin_port) {
            std::cerr << "DROP unexpected peer " << udp::address(incoming->peer) << '\n';
            continue;
        }
        std::string reason;
        auto packet = wire::decode(incoming->bytes, reason);
        if (!packet || packet->type != wire::PacketType::PONG) {
            std::cerr << "DROP " << (packet ? "unexpected type" : reason) << '\n';
            continue;
        }
        const auto pong = wire::readPong(packet->payload);
        if (!pong) { std::cerr << "DROP invalid PONG\n"; continue; }
        // Только разность двух меток одного и того же узла имеет смысл.
        csv.write(meter.onPong(packet->sequence, pong->clientSendTimeUs, received),
                  pong->serverSendTimeUs - pong->serverReceiveTimeUs);
    }
    csv.write(meter.expire(udp::nowUs()));
    const auto stats = meter.summary();
    report(stats);
    return stats.received ? 0 : 1;
}
} // namespace measurement
