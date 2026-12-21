#include "../protocol/protocol.hpp"

#include <iostream>

namespace {
using namespace wire;

// Независимые образцы из docs/Protocol_Specification.md (Python struct + zlib).
const Bytes samplePing{
    0x04, 0xfa, 0xce, 0, 8, 0, 3, 0, 1, 2, 3, 4, 5, 6, 7, 8
};
const Bytes samplePong{
    0x05, 0xfa, 0xce, 0, 24, 0, 3, 0, 1, 2, 3, 4, 5, 6, 7, 8,
    0, 0, 0, 0, 0, 0x0f, 0x42, 0x40, 0, 0, 0, 0, 0, 0x10, 0x05, 0x90
};
const Bytes sampleShot{3, 0, 3, 0, 1, 0, 3, 1, 0xbf, 0x56, 0xa4, 0xc8, 1};
const Bytes sampleAck{6, 0xfa, 0xce, 0, 2, 0, 3, 0, 0xfa, 0xce};
constexpr uint64_t clientUs = 0x0102030405060708ULL;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void expectDrop(const Bytes& data) {
    std::string reason;
    require(!decode(data, reason), "invalid datagram accepted");
    require(!reason.empty(), "missing log reason");
}

void timePackets() {
    require(encode({PacketType::PING, 0xface, ping(clientUs)}) == samplePing, "PING bytes");
    std::string reason = "old error";
    const auto request = decode(samplePing, reason);
    require(request && reason.empty() && request->type == PacketType::PING &&
            request->sequence == 0xface && readPing(request->payload) == clientUs, "read PING");
    require(encode({PacketType::PONG, 0xface, pong(clientUs, 1000000, 1050000)}) == samplePong,
            "PONG bytes");
    const auto response = decode(samplePong, reason);
    require(response && response->type == PacketType::PONG && response->sequence == 0xface,
            "PONG header");
    const auto stamps = readPong(response->payload);
    require(stamps && stamps->clientSendTimeUs == clientUs && stamps->serverReceiveTimeUs == 1000000 &&
            stamps->serverSendTimeUs == 1050000, "PONG timestamps");

    // Нулевые метки и совпадающие времена приёма и отправки допустимы.
    const auto zero = decode(encode({PacketType::PONG, 0, pong(0, 0, 0)}), reason);
    require(zero && zero->sequence == 0, "zero timestamp");
    const auto high = decode(encode({PacketType::PING, UINT16_MAX, ping(UINT64_MAX)}), reason);
    require(high && high->sequence == UINT16_MAX && readPing(high->payload) == UINT64_MAX,
            "max unsigned values");
}

void gamePackets() {
    require(encode({PacketType::SHOOT, 3, {1}}) == sampleShot, "game CRC and version");
    std::string reason;
    const auto shot = decode(sampleShot, reason);
    require(shot && shot->requiresAck && shot->sequence == 3 && shot->type == PacketType::SHOOT &&
            shot->payload == Bytes{1}, "read SHOOT");
    const auto position = movement({2.5f, 1, -3.25f});
    require(position == Bytes{0x40,0x20,0,0, 0x3f,0x80,0,0, 0xc0,0x50,0,0}, "float32 bytes");
    const auto decoded = readMovement(position);
    require(decoded && decoded->x == 2.5f && decoded->y == 1 && decoded->z == -3.25f,
            "read MOVEMENT");
    // Повреждение любого одиночного бита должно обнаруживаться до выполнения SHOOT.
    for (size_t i = 0; i < sampleShot.size(); ++i) {
        auto wrong = sampleShot;
        wrong[i] ^= 1;
        expectDrop(wrong);
    }
}

void ackPackets() {
    std::string reason;
    require(encode(ack(0xface)) == sampleAck, "ACK bytes");
    const auto packet = decode(sampleAck, reason);
    require(packet && !packet->requiresAck && packet->type == PacketType::ACK &&
            readAck(packet->payload)->acknowledgedSequence == 0xface, "ACK payload");
    for (auto seq : {0, 65535}) {
        const auto valid = decode(encode(ack(static_cast<uint16_t>(seq))), reason);
        require(valid && valid->sequence == seq, "ACK sequence boundary");
    }
    auto wrong = sampleAck;
    wrong.back() ^= 1;
    expectDrop(wrong);
    wrong = sampleAck;
    wrong[4] = 1;
    wrong.pop_back();
    expectDrop(wrong);
    for (const Bytes* bytes : {&sampleAck, &samplePing, &samplePong, &sampleShot}) {
        wrong = *bytes;
        wrong[7] ^= 1;
        expectDrop(wrong);
        wrong[7] = 2;
        expectDrop(wrong);
    }
    require(!readAck({}) && !readAck({0, 1, 2}), "invalid ACK size");
}

void invalidPackets() {
    for (const Bytes* bytes : {&samplePing, &samplePong, &sampleShot, &sampleAck}) {
        for (size_t n = 0; n < bytes->size(); ++n)
            expectDrop(Bytes(bytes->begin(), bytes->begin() + n));
        auto wrong = *bytes;
        wrong.push_back(0);
        expectDrop(wrong);
        wrong = *bytes;
        wrong[0] = 77;
        expectDrop(wrong);
        wrong = *bytes;
        wrong[6] = 1;
        expectDrop(wrong);
        wrong = *bytes;
        wrong[3] = 0xff;
        expectDrop(wrong);
    }
    auto wrong = samplePing;
    wrong[0] = static_cast<uint8_t>(PacketType::PONG);
    expectDrop(wrong); // длина соответствует дейтаграмме, но не типу
    wrong = samplePong;
    wrong[0] = static_cast<uint8_t>(PacketType::PING);
    expectDrop(wrong);
    wrong = samplePong;
    wrong[16] = 1; // часы сервера идут назад
    expectDrop(wrong);
    expectDrop(Bytes(maxDatagramSize + 1));
    require(!ReadU16(samplePing, 15) && !ReadU64(samplePing, 9) &&
            !ReadU16(samplePing, SIZE_MAX) && !ReadU64(samplePing, SIZE_MAX),
            "unchecked integer read");
    require(!readPing(Bytes(7)) && !readPing(Bytes(9)) &&
            !readPong(Bytes(23)) && !readPong(Bytes(25)), "incorrect payload length accepted");
    require(!readPong(pong(110, 30, 29)), "inverted server timestamps accepted");
}
} // namespace

int main() try {
    timePackets();
    gamePackets();
    ackPackets();
    invalidPackets();
    std::cout << "OK protocol: ACK, PING/PONG, game packets, byte order, CRC32, invalid datagrams\n";
} catch (const std::exception& e) {
    std::cerr << "FAIL protocol: " << e.what() << '\n';
    return 1;
}
