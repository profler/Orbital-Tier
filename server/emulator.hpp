#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>

// Модель канала v1.0 меняет только доставку PONG. Два независимых генератора
// позволяют менять задержку без изменения набора пропущенных ответов.
class Emulator {
    std::string profile;
    std::mt19937 delays, losses;
    std::array<bool, 100> dropped{};
    size_t index = 0;

    void nextBlock() {
        dropped.fill(false);
        // Пять разных позиций на каждые сто запросов (частичная перестановка).
        std::array<size_t, 100> positions{};
        for (size_t i = 0; i < positions.size(); ++i) positions[i] = i;
        for (size_t i = 0; i < 5; ++i) {
            const size_t j = i + losses() % (100 - i);
            std::swap(positions[i], positions[j]);
            dropped[positions[i]] = true;
        }
    }

public:
    Emulator(const std::string& id, uint32_t seed)
        : profile(id), delays(seed), losses(seed ^ 0x9e3779b9u) {
        if (id != "baseline" && id != "delay_50" && id != "delay_100" &&
            id != "jitter" && id != "loss_5" && id != "combined")
            throw std::invalid_argument("Unknown profile: " + id);
    }

    std::optional<unsigned> nextDelayMs() {
        unsigned ms = 0;
        if (profile == "delay_50") ms = 50;
        if (profile == "delay_100") ms = 100;
        if (profile == "jitter") ms = 50 + delays() % 101;
        if (profile == "combined") ms = 70 + delays() % 61;
        if (profile == "combined" || profile == "loss_5") {
            if (index == 0) nextBlock();
            const bool lost = dropped[index];
            index = (index + 1) % dropped.size();
            if (lost) return std::nullopt;
        }
        return ms;
    }
};
