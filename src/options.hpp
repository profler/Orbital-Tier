#pragma once

#include <charconv>
#include <stdexcept>
#include <string>

inline int number(const std::string& text, int low, int high) {
    int value{};
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end || value < low || value > high)
        throw std::invalid_argument("Invalid number: " + text);
    return value;
}

inline std::string argument(int& i, int argc, char** argv) {
    if (i + 1 >= argc) throw std::invalid_argument("Missing value for " + std::string(argv[i]));
    return argv[++i];
}
