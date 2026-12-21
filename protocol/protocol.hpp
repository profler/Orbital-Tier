#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace wire {
using Bytes = std::vector<uint8_t>;
constexpr uint16_t protocolVersion = 3;
constexpr size_t headerSize = 8;                // type, sequence, size, version, requiresAck
constexpr size_t gameHeaderSize = headerSize + 4; // расширение CRC32 для игры
constexpr size_t maxDatagramSize = 65507;       // UDP/IPv4 без опций IP

enum class PacketType : uint8_t {
    AUTH = 1, MOVEMENT = 2, SHOOT = 3, PING = 4, PONG = 5, ACK = 6,
    STATE = 128, ERROR_REPLY = 255
};
enum class Error : uint8_t {
    BadCredentials = 1, NoSession, InvalidData, OldSequence, AccountBusy
};

inline const char* name(PacketType type) {
    switch (type) {
        case PacketType::AUTH:        return "AUTH";
        case PacketType::MOVEMENT:    return "MOVEMENT";
        case PacketType::SHOOT:       return "SHOOT";
        case PacketType::PING:        return "PING";
        case PacketType::PONG:        return "PONG";
        case PacketType::ACK:         return "ACK";
        case PacketType::STATE:       return "STATE";
        case PacketType::ERROR_REPLY: return "ERROR";
    }
    return "UNKNOWN";
}

struct Packet {
    PacketType type;
    uint16_t sequence;
    Bytes payload;
    bool requiresAck = (type == PacketType::SHOOT);
};
struct Position { float x = 0, y = 0, z = 0; };
struct State {
    uint8_t playerId;
    Position position;
    uint32_t shots, personalScore, teamScore;
};
struct Credentials { std::string login, password; };

// Записываем поля по одному, чтобы не отправлять выравнивание структур C++.
inline void WriteU16(Bytes& data, uint16_t v) {
    data.push_back(static_cast<uint8_t>(v >> 8));
    data.push_back(static_cast<uint8_t>(v));
}
inline void WriteU64(Bytes& data, uint64_t v) {
    for (int shift = 56; shift >= 0; shift -= 8)
        data.push_back(static_cast<uint8_t>(v >> shift));
}
inline void put32(Bytes& data, uint32_t v) {
    WriteU16(data, static_cast<uint16_t>(v >> 16));
    WriteU16(data, static_cast<uint16_t>(v));
}
inline void putFloat(Bytes& data, float value) {
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    put32(data, bits);
}

// Сначала проверяем смещение, чтобы не допустить переполнения offset + width.
inline std::optional<uint16_t> ReadU16(const Bytes& data, size_t offset) {
    if (offset > data.size() || data.size() - offset < 2) return std::nullopt;
    return static_cast<uint16_t>((uint16_t(data[offset]) << 8) | data[offset + 1]);
}
inline std::optional<uint64_t> ReadU64(const Bytes& data, size_t offset) {
    if (offset > data.size() || data.size() - offset < 8) return std::nullopt;
    uint64_t value = 0;
    for (size_t i = 0; i < 8; ++i) value = (value << 8) | data[offset + i];
    return value;
}

// Декодеры игровых сообщений проверяют длину до чтения полей фиксированной ширины.
inline uint32_t get32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
inline float getFloat(const uint8_t* p) {
    uint32_t bits = get32(p);
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

struct AckPayload { uint16_t acknowledgedSequence; };

inline Packet ack(uint16_t sequence) {
    Bytes payload;
    WriteU16(payload, sequence);
    return {PacketType::ACK, sequence, payload, false};
}
inline std::optional<AckPayload> readAck(const Bytes& data) {
    if (data.size() != 2) return std::nullopt;
    return AckPayload{*ReadU16(data, 0)};
}

struct Pong {
    uint64_t clientSendTimeUs, serverReceiveTimeUs, serverSendTimeUs;
};

inline Bytes ping(uint64_t clientSendTimeUs) {
    Bytes payload;
    payload.reserve(8);
    WriteU64(payload, clientSendTimeUs);
    return payload;
}
inline Bytes pong(uint64_t clientSendTimeUs, uint64_t serverReceiveTimeUs, uint64_t serverSendTimeUs) {
    Bytes payload;
    payload.reserve(24);
    WriteU64(payload, clientSendTimeUs);
    WriteU64(payload, serverReceiveTimeUs);
    WriteU64(payload, serverSendTimeUs);
    return payload;
}
inline std::optional<uint64_t> readPing(const Bytes& data) {
    if (data.size() != 8) return std::nullopt;
    return ReadU64(data, 0);
}
inline std::optional<Pong> readPong(const Bytes& data) {
    if (data.size() != 24) return std::nullopt;
    const auto client = ReadU64(data, 0);
    const auto received = ReadU64(data, 8);
    const auto sent = ReadU64(data, 16);
    // Сравнивать можно только две метки одного и того же сервера.
    if (!client || !received || !sent || *sent < *received) return std::nullopt;
    return Pong{*client, *received, *sent};
}

// Тип пакета однозначно задаёт границу между заголовком и полезной нагрузкой.
inline size_t headerBytes(PacketType type) {
    switch (type) {
        case PacketType::PING:
        case PacketType::PONG:
        case PacketType::ACK:
            return headerSize;
        case PacketType::AUTH:
        case PacketType::MOVEMENT:
        case PacketType::SHOOT:
        case PacketType::STATE:
        case PacketType::ERROR_REPLY:
            return gameHeaderSize;
    }
    return 0;
}

// CRC-32/ISO-HDLC только для игровых пакетов. Байты самой суммы пропускаем.
inline uint32_t checksum(const Bytes& data) {
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < data.size(); ++i) {
        if (i >= headerSize && i < gameHeaderSize) continue;
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xedb88320u : 0u);
    }
    return ~crc;
}

inline Bytes encode(const Packet& p) {
    const auto size = headerBytes(p.type);
    if (!size) throw std::invalid_argument("Unknown packet type");
    if (p.requiresAck != (p.type == PacketType::SHOOT))
        throw std::invalid_argument("Invalid requiresAck");
    if (p.type == PacketType::ACK) {
        const auto a = readAck(p.payload);
        if (!a || a->acknowledgedSequence != p.sequence)
            throw std::invalid_argument("Invalid ACK");
    }
    if (p.payload.size() > maxDatagramSize - size)
        throw std::length_error("Payload too large for UDP/IPv4");
    if (p.type == PacketType::PING && !readPing(p.payload))
        throw std::invalid_argument("Invalid PING");
    if (p.type == PacketType::PONG && !readPong(p.payload))
        throw std::invalid_argument("Invalid PONG");

    Bytes data;
    data.reserve(size + p.payload.size());
    data.push_back(static_cast<uint8_t>(p.type));
    WriteU16(data, p.sequence);
    WriteU16(data, static_cast<uint16_t>(p.payload.size()));
    WriteU16(data, protocolVersion);
    data.push_back(p.requiresAck ? 1 : 0);
    data.resize(size);
    data.insert(data.end(), p.payload.begin(), p.payload.end());
    if (size == gameHeaderSize) {
        const uint32_t crc = checksum(data);
        for (int i = 0; i < 4; ++i)
            data[headerSize + i] = static_cast<uint8_t>(crc >> (24 - 8 * i));
    }
    return data;
}

inline std::optional<Packet> decode(const Bytes& data, std::string& reason) {
    const auto reject = [&](const char* why) {
        reason = why;
        return std::nullopt;
    };
    reason.clear();
    if (data.size() < headerSize) return reject("short header");
    if (data.size() > maxDatagramSize) return reject("datagram too large");
    const auto type = static_cast<PacketType>(data[0]);
    const size_t size = headerBytes(type);
    if (!size) return reject("unknown packet type");
    if (data.size() < size) return reject("short header");
    const auto seq = ReadU16(data, 1);
    const auto length = ReadU16(data, 3);
    const auto version = ReadU16(data, 5);
    if (!seq || !length || !version) return reject("short header");
    if (*version != protocolVersion) return reject("protocol version");
    if (data.size() - size != *length) return reject("length");
    if (data[7] != (type == PacketType::SHOOT ? 1 : 0)) return reject("requiresAck");
    if (type == PacketType::ACK && (*length != 2 || ReadU16(data, headerSize) != seq))
        return reject("ACK length or sequence");
    if (type == PacketType::PING && *length != 8) return reject("PING length");
    if (type == PacketType::PONG && *length != 24) return reject("PONG length");
    if (size == gameHeaderSize && get32(data.data() + headerSize) != checksum(data))
        return reject("CRC32");

    Packet packet{type, *seq, Bytes(data.begin() + size, data.end()), data[7] == 1};
    if (type == PacketType::PONG && !readPong(packet.payload))
        return reject("PONG timestamps");
    return packet;
}

inline bool validText(const std::string& text, size_t limit) {
    return !text.empty() && text.size() <= limit &&
        std::all_of(text.begin(), text.end(), [](unsigned char ch) {
            return ch >= 0x21 && ch <= 0x7e;
        });
}
inline Bytes auth(const Credentials& user) {
    if (!validText(user.login, 16) || !validText(user.password, 32))
        throw std::invalid_argument("Invalid AUTH fields");
    Bytes data{static_cast<uint8_t>(user.login.size())};
    data.insert(data.end(), user.login.begin(), user.login.end());
    data.push_back(static_cast<uint8_t>(user.password.size()));
    data.insert(data.end(), user.password.begin(), user.password.end());
    return data;
}
inline std::optional<Credentials> readAuth(const Bytes& data) {
    if (data.size() < 2) return std::nullopt;
    const size_t split = 1 + data[0];
    if (split >= data.size() || split + 1 + data[split] != data.size())
        return std::nullopt;
    Credentials user{std::string(data.begin() + 1, data.begin() + split),
                     std::string(data.begin() + split + 1, data.end())};
    if (!validText(user.login, 16) || !validText(user.password, 32)) return std::nullopt;
    return user;
}

inline Bytes movement(const Position& pos) {
    Bytes data;
    for (float v : {pos.x, pos.y, pos.z}) putFloat(data, v);
    return data;
}
inline std::optional<Position> readMovement(const Bytes& data) {
    if (data.size() != 12) return std::nullopt;
    const auto* p = data.data();
    return Position{getFloat(p), getFloat(p + 4), getFloat(p + 8)};
}

inline Bytes state(const State& s) {
    Bytes data = movement(s.position);
    data.insert(data.begin(), s.playerId);
    put32(data, s.shots);
    put32(data, s.personalScore);
    put32(data, s.teamScore);
    return data;
}
inline std::optional<State> readState(const Bytes& data) {
    if (data.size() != 25) return std::nullopt;
    const auto* p = data.data();
    return State{p[0], {getFloat(p + 1), getFloat(p + 5), getFloat(p + 9)},
                 get32(p + 13), get32(p + 17), get32(p + 21)};
}
} // namespace wire
