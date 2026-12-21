#pragma once
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

struct PendingPacket {
    std::uint16_t sequence;
    std::vector<std::uint8_t> rawBytes;
    std::uint64_t firstSentAtUs;
    std::uint64_t lastSentAtUs;
    std::uint32_t attempts = 1;
};

// Часы и сокет принадлежат вызывающей стороне. Одна попытка уже сделана в OnSent.
class ReliableChannel {
public:
    explicit ReliableChannel(std::uint32_t maxAttempts = 5);
    void OnSent(std::uint16_t sequence, std::vector<std::uint8_t> rawBytes, std::uint64_t nowUs);
    bool OnAckReceived(std::uint16_t sequence);
    // Указатели действуют до удаления соответствующих записей. Сразу отправьте их байты.
    std::vector<const PendingPacket*> CollectForRetransmission(std::uint64_t nowUs,
                                                              std::uint64_t adaptiveTimeoutUs);
    std::size_t PendingCount() const { return pending_.size(); }
    std::size_t FailedCount() const { return failed_.size(); }
    const std::vector<std::uint16_t>& Failed() const { return failed_; }
private:
    std::uint32_t maxAttempts_;
    std::unordered_map<std::uint16_t, PendingPacket> pending_;
    std::vector<std::uint16_t> failed_;
};
