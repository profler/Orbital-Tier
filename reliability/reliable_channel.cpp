#include "reliable_channel.hpp"
#include <stdexcept>
#include <utility>

ReliableChannel::ReliableChannel(std::uint32_t maxAttempts) : maxAttempts_(maxAttempts) {
    if (!maxAttempts) throw std::invalid_argument("maxAttempts must be positive");
}

void ReliableChannel::OnSent(std::uint16_t sequence, std::vector<std::uint8_t> rawBytes,
                             std::uint64_t nowUs) {
    if (!pending_.emplace(sequence, PendingPacket{sequence, std::move(rawBytes), nowUs, nowUs}).second)
        throw std::logic_error("sequence already pending");
}

bool ReliableChannel::OnAckReceived(std::uint16_t sequence) {
    return pending_.erase(sequence) == 1;
}

std::vector<const PendingPacket*> ReliableChannel::CollectForRetransmission(
        std::uint64_t nowUs, std::uint64_t adaptiveTimeoutUs) {
    if (!adaptiveTimeoutUs) throw std::invalid_argument("RTO must be positive");
    std::vector<const PendingPacket*> due;
    for (auto it = pending_.begin(); it != pending_.end();) {
        auto& p = it->second;
        // Вычитание после проверки порядка работает и у границы uint64_t.
        if (nowUs < p.lastSentAtUs || nowUs - p.lastSentAtUs < adaptiveTimeoutUs) {
            ++it;
        } else if (p.attempts >= maxAttempts_) {
            failed_.push_back(p.sequence);
            it = pending_.erase(it);
        } else {
            ++p.attempts;
            p.lastSentAtUs = nowUs;
            due.push_back(&p);
            ++it;
        }
    }
    return due;
}
