#pragma once

#include "../protocol/protocol.hpp"
#include <array>
#include <chrono>
#include <cmath>

struct Player {
    wire::Position position{};
    uint32_t shots = 0;
    uint32_t score = 0;

    bool move(wire::Position next) {
        for (float v : {next.x, next.y, next.z})
            if (!std::isfinite(v) || std::abs(v) > 20.0f) return false;
        position = next;
        return true;
    }

    bool shoot(uint8_t weaponId) {
        if (weaponId != 1 && weaponId != 2) return false;
        ++shots;
        // Выстрел вдоль +Z. Попадание проверяем в плоскости мишени z = 10.
        const float dx = position.x - 2, dy = position.y - 1;
        const float radius = weaponId == 1 ? 0.5f : 1.0f;
        if (position.z < 10 && dx * dx + dy * dy <= radius * radius)
            score += weaponId == 1 ? 2 : 1;
        return true;
    }
};

using Clock = std::chrono::steady_clock;
struct Session {
    std::string endpoint;
    uint16_t lastSequence = 0;
    Clock::time_point lastActive{};

    bool accepts(uint16_t next) const {
        // Вычитание по модулю 2^16 допускает переход 65535 -> 0.
        const auto delta = static_cast<uint16_t>(next - lastSequence);
        return delta > 0 && delta < 32768;
    }
};

class GameWorld {
    const std::array<wire::Credentials, 2> accounts{{
        {"pilot1", "pulse1"}, {"pilot2", "pulse2"}
    }};
    std::array<Player, 2> players{};
    std::array<Session, 2> sessions{};

public:
    wire::Packet process(const std::string& peer, const wire::Packet& request,
                         Clock::time_point now = Clock::now()) {
        using namespace wire;
        const auto error = [&](Error code) {
            return Packet{PacketType::ERROR_REPLY, request.sequence, {static_cast<uint8_t>(code)}};
        };

        // У сессии и игрока один индекс. При выходе очки игрока сохраняются.
        size_t index = sessions.size();
        for (size_t i = 0; i < sessions.size(); ++i) {
            auto& current = sessions[i];
            if (now - current.lastActive >= std::chrono::seconds(30)) current = {};
            if (current.endpoint == peer) index = i;
        }
        if (request.type == PacketType::AUTH) {
            const auto user = readAuth(request.payload);
            if (!user) return error(Error::InvalidData);
            size_t account = 0;
            while (account < accounts.size() &&
                   (accounts[account].login != user->login ||
                    accounts[account].password != user->password)) ++account;
            if (account == accounts.size()) return error(Error::BadCredentials);
            if (index != account &&
                (index != sessions.size() || !sessions[account].endpoint.empty()))
                return error(Error::AccountBusy);
            index = account;
        } else {
            if (request.type != PacketType::MOVEMENT && request.type != PacketType::SHOOT)
                return error(Error::InvalidData);
            if (index == sessions.size()) return error(Error::NoSession);
        }

        auto& session = sessions[index];
        if (!session.endpoint.empty() && !session.accepts(request.sequence))
            return error(Error::OldSequence);

        auto& player = players[index];
        if (request.type == PacketType::MOVEMENT) {
            const auto position = readMovement(request.payload);
            if (!position || !player.move(*position)) return error(Error::InvalidData);
        }
        if (request.type == PacketType::SHOOT) {
            if (request.payload.size() != 1 || !player.shoot(request.payload[0]))
                return error(Error::InvalidData);
        }
        session = {peer, request.sequence, now};
        const State snapshot{static_cast<uint8_t>(index + 1), player.position, player.shots,
                             player.score, players[0].score + players[1].score};
        return {PacketType::STATE, request.sequence, state(snapshot)};
    }
};
