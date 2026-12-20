#pragma once

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace udp {
#ifdef _WIN32
using Handle = SOCKET;
using Length = int;
constexpr Handle invalid = INVALID_SOCKET;
inline int lastError() { return WSAGetLastError(); }
#else
using Handle = int;
using Length = socklen_t;
constexpr Handle invalid = -1;
inline int lastError() { return errno; }
#endif

[[noreturn]] inline void fail(const std::string& operation) {
    throw std::runtime_error(operation + " (socket error " + std::to_string(lastError()) + ")");
}

struct Runtime {
#ifdef _WIN32
    UINT previousCodePage = GetConsoleOutputCP();
    Runtime() {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
            throw std::runtime_error("WSAStartup failed");
        if (previousCodePage) SetConsoleOutputCP(CP_UTF8);
    }
    ~Runtime() {
        WSACleanup();
        if (previousCodePage) SetConsoleOutputCP(previousCodePage);
    }
#endif
};

inline sockaddr_in endpoint(const std::string& ip, uint16_t port) {
    sockaddr_in result{};
    result.sin_family = AF_INET;
    result.sin_port = htons(port);
    if (inet_pton(AF_INET, ip.c_str(), &result.sin_addr) != 1)
        throw std::runtime_error("Invalid IPv4 address: " + ip);
    return result;
}

inline std::string address(const sockaddr_in& peer) {
    char ip[INET_ADDRSTRLEN]{};
    if (!inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip))) fail("inet_ntop");
    return std::string(ip) + ":" + std::to_string(ntohs(peer.sin_port));
}

struct Datagram {
    sockaddr_in peer{};
    std::vector<uint8_t> bytes;
};

class Socket {
    Handle fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
public:
    Socket() {
        if (fd == invalid) fail("socket");
    }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket() {
#ifdef _WIN32
        closesocket(fd);
#else
        close(fd);
#endif
    }

    void bindTo(const sockaddr_in& local) {
        if (::bind(fd, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) < 0)
            fail("bind");
    }

    sockaddr_in localAddress() const {
        sockaddr_in local{};
        Length size = sizeof(local);
        if (getsockname(fd, reinterpret_cast<sockaddr*>(&local), &size) < 0)
            fail("getsockname");
        return local;
    }

    void send(const sockaddr_in& to, const std::vector<uint8_t>& bytes) const {
        const auto count = sendto(fd, reinterpret_cast<const char*>(bytes.data()),
                                  static_cast<int>(bytes.size()), 0,
                                  reinterpret_cast<const sockaddr*>(&to), sizeof(to));
        if (count < 0 || static_cast<size_t>(count) != bytes.size()) fail("sendto");
    }

    std::optional<Datagram> receive(int timeoutMs = -1) const {
        if (timeoutMs >= 0) {
            fd_set ready;
            FD_ZERO(&ready);
            FD_SET(fd, &ready);
            timeval timeout{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
#ifdef _WIN32
            const int count = select(0, &ready, nullptr, nullptr, &timeout);
#else
            const int count = select(fd + 1, &ready, nullptr, nullptr, &timeout);
#endif
            if (count < 0) fail("select");
            if (count == 0) return std::nullopt;
        }
        // Буфер вмещает целую IPv4-дейтаграмму, включая некорректный длинный пакет.
        std::array<uint8_t, 65536> buffer;
        Datagram packet;
        Length size = sizeof(packet.peer);
        const auto n = recvfrom(fd, reinterpret_cast<char*>(buffer.data()),
                                static_cast<int>(buffer.size()), 0,
                                reinterpret_cast<sockaddr*>(&packet.peer), &size);
        if (n < 0) {
#ifdef _WIN32
            // ICMP «порт недоступен» после отправки исчезнувшему клиенту.
            if (lastError() == WSAECONNRESET) return std::nullopt;
#else
            if (lastError() == EINTR) return std::nullopt;
#endif
            fail("recvfrom");
        }
        packet.bytes.assign(buffer.begin(), buffer.begin() + n);
        return packet;
    }
};
} // namespace udp
