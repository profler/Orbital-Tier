#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace wire {
using Bytes = std::vector<uint8_t>;
constexpr size_t headerSize = 9;

enum class PacketType : uint8_t {
    AUTH = 1, MOVEMENT = 2, SHOOT = 3, STATE = 128, ERROR_REPLY = 255
};
enum class Error : uint8_t {
    BadCredentials = 1, NoSession, InvalidData, OldSequence, AccountBusy
};

inline const char* name(PacketType type) {
    switch (type) {
        case PacketType::AUTH:        return "AUTH";
        case PacketType::MOVEMENT:    return "MOVEMENT";
        case PacketType::SHOOT:       return "SHOOT";
        case PacketType::STATE:       return "STATE";
        case PacketType::ERROR_REPLY: return "ERROR";
    }
    return "UNKNOWN";
}

struct Packet {
    PacketType type;
    uint16_t sequence;
    Bytes payload;
};
struct Position { float x = 0, y = 0, z = 0; };
struct State {
    uint8_t playerId;
    Position position;
    uint32_t shots, personalScore, teamScore;
};
struct Credentials { std::string login, password; };

// Записываем поля по одному, чтобы не отправлять выравнивание структур C++.
inline void put16(Bytes& data, uint16_t v) {
    data.push_back(static_cast<uint8_t>(v >> 8));
    data.push_back(static_cast<uint8_t>(v));
}
inline void put32(Bytes& data, uint32_t v) {
    put16(data, static_cast<uint16_t>(v >> 16));
    put16(data, static_cast<uint16_t>(v));
}
inline void putFloat(Bytes& data, float value) {
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    put32(data, bits);
}

// Длину входного буфера проверяет декодер конкретного сообщения до чтения.
inline uint16_t get16(const uint8_t* p) {
    return static_cast<uint16_t>((p[0] << 8) | p[1]);
}
inline uint32_t get32(const uint8_t* p) {
    return (uint32_t(get16(p)) << 16) | get16(p + 2);
}
inline float getFloat(const uint8_t* p) {
    uint32_t bits = get32(p);
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

// CRC-32/ISO-HDLC от полей заголовка до Checksum и всей нагрузки.
inline uint32_t checksum(const Bytes& data) {
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < data.size(); ++i) {
        if (i >= 5 && i < headerSize) continue;
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xedb88320u : 0u);
    }
    return ~crc;
}

inline Bytes encode(const Packet& p) {
    if (p.payload.size() > 65507 - headerSize)
        throw std::length_error("Payload too large for UDP/IPv4");
    Bytes data{static_cast<uint8_t>(p.type)};
    put16(data, p.sequence);
    put16(data, static_cast<uint16_t>(p.payload.size()));
    data.resize(headerSize);
    data.insert(data.end(), p.payload.begin(), p.payload.end());
    const uint32_t crc = checksum(data);
    for (int i = 0; i < 4; ++i)
        data[5 + i] = static_cast<uint8_t>(crc >> (24 - 8 * i));
    return data;
}

inline std::optional<Packet> decode(const Bytes& data, std::string& reason) {
    if (data.size() < headerSize) reason = "short header";
    else if (data.size() != headerSize + get16(data.data() + 3)) reason = "length";
    else if (get32(data.data() + 5) != checksum(data)) reason = "CRC32";
    else {
        return Packet{static_cast<PacketType>(data[0]), get16(data.data() + 1),
                      Bytes(data.begin() + headerSize, data.end())};
    }
    return std::nullopt;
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
