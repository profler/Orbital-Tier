#pragma once
#include "../protocol/protocol.hpp"
#include "../telemetry/telemetry.hpp"
#include "../reliability/reliable_channel.hpp"
#include "../reliability/adaptive_timeout.hpp"
#include "../transport/udp.hpp"
#include "../transport/timing.hpp"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>

namespace delivery {
struct Result {
    std::uint64_t firstUs = 0, endUs = 0;
    std::uint32_t attempts = 1;
    double initialRtoMs = 0;
    std::optional<double> ackMs;
    std::optional<wire::Packet> reply;
};

// В игровом режиме в каждый момент ожидается результат одной команды.
// Сетевой ввод и планирование находятся здесь, а не в ReliableChannel.
class Exchange {
    udp::Socket socket_;
    sockaddr_in server_;
    ReliableChannel channel_;
    AdaptiveTimeout timeout_;
    telemetry::Telemetry probes_{"game"};
    std::uint16_t probeSequence_ = 0;

    std::optional<wire::Packet> receive(int waitMs, std::uint16_t sequence, std::uint64_t& now) {
        auto datagram = socket_.receive(waitMs);
        now = udp::nowUs();
        if (!datagram || datagram->peer.sin_port != server_.sin_port ||
            datagram->peer.sin_addr.s_addr != server_.sin_addr.s_addr) return std::nullopt;
        std::string reason;
        auto packet = wire::decode(datagram->bytes, reason);
        if (!packet || packet->sequence != sequence) return std::nullopt;
        return packet;
    }

public:
    Exchange(sockaddr_in server, std::uint32_t attempts) : server_(server), channel_(attempts) {}
    const AdaptiveTimeout& timer() const { return timeout_; }
    std::size_t failed() const { return channel_.FailedCount(); }

    // PING использует собственную нумерацию и ту же проверку эха, что и в ПР № 2.
    std::optional<double> probe() {
        const auto seq = ++probeSequence_;
        const auto start = udp::nowUs();
        if (!probes_.onPingSent(seq, start)) throw std::logic_error("Probe table full");
        socket_.send(server_, wire::encode({wire::PacketType::PING, seq, wire::ping(start)}));
        const auto deadline = start + telemetry::timeoutUs;
        auto now = udp::nowUs();
        while (now <= deadline) {
            auto reply = receive(udp::waitMs(deadline, now), seq, now);
            if (!reply || reply->type != wire::PacketType::PONG) continue;
            const auto pong = wire::readPong(reply->payload);
            for (const auto& event : probes_.onPong(seq, pong->clientSendTimeUs, now)) {
                if (event.rttMs) {
                    timeout_.OnSample(*event.rttMs);
                    return event.rttMs;
                }
            }
        }
        probes_.expire(now);
        return std::nullopt;
    }

    Result send(const wire::Packet& command) {
        using wire::PacketType;
        const auto seq = command.sequence;
        auto bytes = wire::encode(command);
        Result result;
        result.initialRtoMs = timeout_.RtoMs();
        const auto rto = timeout_.RtoUs();
        result.firstUs = udp::nowUs();
        socket_.send(server_, bytes);
        if (command.requiresAck) channel_.OnSent(seq, std::move(bytes), result.firstUs);
        auto lastSend = result.firstUs;
        auto stateDeadline = lastSend + 500000ULL;
        while (true) {
            auto now = udp::nowUs();
            for (const auto* p : channel_.CollectForRetransmission(now, rto)) {
                socket_.send(server_, p->rawBytes);
                lastSend = p->lastSentAtUs;
                result.attempts = p->attempts;
                std::cout << "[retry #" << p->sequence << " attempt=" << p->attempts << "] ";
            }
            const bool pending = channel_.PendingCount() != 0;
            if (command.requiresAck && !pending && !result.ackMs) {
                result.endUs = now;
                std::cerr << "failed #" << seq << " Выстрел не подтверждён сервером. Попыток "
                          << result.attempts << ".\n";
                break;
            }
            if (!pending && (result.reply || now >= stateDeadline)) break;
            const auto deadline = pending ? lastSend + rto : stateDeadline;
            auto packet = receive(std::min(20, udp::waitMs(deadline, now)), seq, now);
            if (!packet) continue;
            if (packet->type == PacketType::ACK) {
                // decode уже сверил заголовок с двухбайтовой нагрузкой ACK.
                if (channel_.OnAckReceived(seq)) {
                    result.ackMs = (now - result.firstUs) / 1000.0;
                    result.endUs = now;
                    timeout_.OnAck(*result.ackMs, result.attempts);
                    stateDeadline = now + 500000ULL;
                }
            } else if ((packet->type == PacketType::STATE && wire::readState(packet->payload)) ||
                       (packet->type == PacketType::ERROR_REPLY && packet->payload.size() == 1)) {
                // Снимок может обогнать ACK. Он не снимает запись из pending.
                if (!result.reply) result.reply = std::move(packet);
            }
        }
        return result;
    }
};

class Journal {
    std::ofstream out_;
    std::string id_;
    const std::uint64_t origin_ = udp::nowUs();
public:
    Journal(const std::string& id, const std::string& path) : id_(id) {
        if (id.empty() || id.size() > 48 || id.find_first_not_of(
                "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-") != std::string::npos)
            throw std::invalid_argument("Invalid experiment ID");
        out_.open(path);
        if (!out_) throw std::runtime_error("Cannot write " + path);
        out_ << "experiment_id;sample;sequence;command;sent_at_ms;end_at_ms;attempts;status;"
                "time_to_ack_ms;ping_rtt_ms;rto_start_ms;srtt_ms;rttvar_ms;rto_ms;reply;shots;score\n";
        out_ << std::fixed;
    }

    void write(int sample, std::uint16_t seq, const Result& r, std::optional<double> ping,
               const AdaptiveTimeout& timer) {
        out_ << id_ << ';' << sample << ';' << seq << ";SHOOT;" << std::setprecision(3)
             << (r.firstUs - origin_) / 1000.0 << ';' << (r.endUs - origin_) / 1000.0 << ';'
             << r.attempts << ';' << (r.ackMs ? "acked" : "failed") << ';';
        if (r.ackMs) out_ << *r.ackMs;
        out_ << ';';
        if (ping) out_ << *ping;
        out_ << std::setprecision(6) << ';' << r.initialRtoMs << ';' << timer.SrttMs()
             << ';' << timer.RttVarMs() << ';' << timer.RtoMs() << ';'
             << (r.reply ? wire::name(r.reply->type) : "none") << ';';
        if (r.reply && r.reply->type == wire::PacketType::STATE) {
            const auto state = wire::readState(r.reply->payload).value();
            out_ << state.shots << ';' << state.personalScore;
        } else out_ << ';';
        out_ << std::endl;
        if (!out_) throw std::runtime_error("CSV write failed");
    }
};
} // namespace delivery
