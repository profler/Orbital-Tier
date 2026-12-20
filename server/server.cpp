#include "../transport/options.hpp"
#include "../transport/udp.hpp"
#include "world.hpp"
#include <fstream>
#include <iostream>
#include <sstream>

class GameServer {
    udp::Socket socket;
    GameWorld world;
    std::ofstream logFile;

    void log(const std::string& line) {
        std::cout << line << std::endl;
        logFile << line << std::endl;
    }

    void handle(const udp::Datagram& datagram) {
        const auto peer = udp::address(datagram.peer);
        std::string reason;
        const auto request = wire::decode(datagram.bytes, reason);
        if (!request) {
            log(peer + " DROP " + reason + " bytes=" + std::to_string(datagram.bytes.size()));
            return;
        }
        const auto reply = world.process(peer, *request);
        std::ostringstream line;
        line << peer << " #" << request->sequence << ' ' << wire::name(request->type);
        // Логируем игровые параметры, но никогда не записываем содержимое AUTH.
        if (request->type == wire::PacketType::SHOOT && request->payload.size() == 1)
            line << " weapon=" << int(request->payload[0]);
        line << " -> " << wire::name(reply.type);
        if (reply.type == wire::PacketType::STATE) {
            const auto s = wire::readState(reply.payload).value();
            line << " id=" << int(s.playerId) << " pos=(" << s.position.x << ','
                 << s.position.y << ',' << s.position.z << ") shots=" << s.shots
                 << " score=" << s.personalScore << " team=" << s.teamScore;
        } else {
            line << " code=" << int(reply.payload[0]);
        }
        log(line.str());
        try {
            socket.send(datagram.peer, wire::encode(reply));
        } catch (const std::runtime_error& e) {
            log(peer + " SEND_FAILED " + e.what());
        }
    }

public:
    void run(const std::string& host, uint16_t port, const std::string& logPath) {
        socket.bindTo(udp::endpoint(host, port));
        logFile.open(logPath, std::ios::app);
        if (!logFile) throw std::runtime_error("Cannot open log file: " + logPath);
        log("LISTEN " + udp::address(socket.localAddress()));
        while (true) {
            if (const auto datagram = socket.receive()) handle(*datagram);
        }
    }
};

int main(int argc, char** argv) try {
    [[maybe_unused]] udp::Runtime runtime;
    std::string host = "127.0.0.1", logPath = "server.log";
    uint16_t port = 40000;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "--bind") host = argument(i, argc, argv);
        else if (key == "--port") port = static_cast<uint16_t>(number(argument(i, argc, argv), 0, 65535));
        else if (key == "--log") logPath = argument(i, argc, argv);
        else if (key == "--help") {
            std::cout << "server [--bind IPv4] [--port 0..65535] [--log server.log]\n";
            return 0;
        } else throw std::invalid_argument("Unknown option: " + key);
    }
    GameServer server;
    server.run(host, port, logPath);
} catch (const std::exception& e) {
    std::cerr << "Server: " << e.what() << '\n';
    return 1;
}
