#include "../transport/options.hpp"
#include "../transport/udp.hpp"
#include "../transport/timing.hpp"
#include "world.hpp"
#include "emulator.hpp"
#include <queue>
#include <fstream>
#include <iostream>
#include <sstream>

class GameServer {
    udp::Socket socket;
    GameWorld world;
    std::ofstream logFile;
    Emulator emulator;
    struct Pending {
        sockaddr_in to;
        uint16_t sequence;
        uint64_t clientUs, receivedUs, dueUs;
        bool operator<(const Pending& rhs) const { return dueUs > rhs.dueUs; }
    };
    std::priority_queue<Pending> queue;

    void log(const std::string& line) {
        std::cout << line << std::endl;
        logFile << line << std::endl;
    }

    void replyPong(const Pending& item) {
        const auto sent = udp::nowUs();
        const auto data = wire::pong(item.clientUs, item.receivedUs, sent);
        socket.send(item.to, wire::encode({wire::PacketType::PONG, item.sequence, data}));
        log(udp::address(item.to) + " #" + std::to_string(item.sequence)
            + " PING -> PONG server_us=" + std::to_string(sent - item.receivedUs));
    }

    void handle(const udp::Datagram& datagram, uint64_t receivedUs) {
        const auto peer = udp::address(datagram.peer);
        std::string reason;
        const auto request = wire::decode(datagram.bytes, reason);
        if (!request) {
            log(peer + " DROP " + reason + " bytes=" + std::to_string(datagram.bytes.size()));
            return;
        }
        if (request->type == wire::PacketType::PING) {
            const auto sent = wire::readPing(request->payload);
            if (!sent) { log(peer + " DROP invalid PING"); return; }
            const auto delay = emulator.nextDelayMs();
            if (!delay) {
                log(peer + " #" + std::to_string(request->sequence) + " PING -> SIMULATED_LOSS");
                return;
            }
            const Pending item{datagram.peer, request->sequence, *sent, receivedUs,
                               receivedUs + *delay * 1000ULL};
            if (*delay == 0) replyPong(item);
            else if (queue.size() < 4096) queue.push(item);
            else log(peer + " DROP queue full");
            return;
        }
        if (request->type == wire::PacketType::ACK || request->type == wire::PacketType::PONG || request->type == wire::PacketType::STATE ||
            request->type == wire::PacketType::ERROR_REPLY) {
            log(peer + " DROP unexpected response");
            return;
        }
        // Каждый корректный экземпляр SHOOT получает ACK до обращения к миру,
        // включая повторы и команды, которые будут отклонены игровой логикой.
        if (request->requiresAck)
            socket.send(datagram.peer, wire::encode(wire::ack(request->sequence)));
        bool replayed = false;
        const auto reply = world.process(peer, *request, Clock::now(), &replayed);
        std::ostringstream line;
        line << peer << " #" << request->sequence << ' ' << wire::name(request->type);
        // Логируем игровые параметры, но никогда не записываем содержимое AUTH.
        if (request->type == wire::PacketType::SHOOT && request->payload.size() == 1)
            line << " weapon=" << int(request->payload[0]);
        if (replayed) line << " DUPLICATE";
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
        socket.send(datagram.peer, wire::encode(reply));
    }

public:
    GameServer(const std::string& profile, uint32_t seed) : emulator(profile, seed) {}
    void run(const std::string& host, uint16_t port, const std::string& logPath) {
        socket.bindTo(udp::endpoint(host, port));
        logFile.open(logPath, std::ios::app);
        if (!logFile) throw std::runtime_error("Cannot open log file: " + logPath);
        log("LISTEN " + udp::address(socket.localAddress()));
        while (true) {
            // Отложенные ответы не блокируют приём других PING и игровых команд.
            try {
                while (!queue.empty() && queue.top().dueUs <= udp::nowUs()) {
                    auto next = queue.top();
                    queue.pop();
                    replyPong(next);
                }
                const int wait = queue.empty() ? -1 : udp::waitMs(queue.top().dueUs, udp::nowUs());
                if (auto request = socket.receive(wait)) handle(*request, udp::nowUs());
            } catch (const std::runtime_error& e) {
                log(std::string("I/O error: ") + e.what());
            }
        }
    }
};

int main(int argc, char** argv) try {
    [[maybe_unused]] udp::Runtime runtime;
    std::string host = "127.0.0.1", logPath = "server.log";
    uint16_t port = 40000;
    std::string profile = "baseline";
    uint32_t seed = 2026;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "--bind") host = argument(i, argc, argv);
        else if (key == "--port") port = static_cast<uint16_t>(number(argument(i, argc, argv), 0, 65535));
        else if (key == "--log") logPath = argument(i, argc, argv);
        else if (key == "--profile") profile = argument(i, argc, argv);
        else if (key == "--seed") seed = number(argument(i, argc, argv), 0, 2147483647);
        else if (key == "--help") {
            std::cout << "server [--bind IPv4] [--port 0..65535] [--log server.log] [--seed N]\n"
                      << "       [--profile baseline|delay_50|delay_100|jitter|loss_5|combined]\n";
            return 0;
        } else throw std::invalid_argument("Unknown option: " + key);
    }
    udp::TimerResolution timer(profile != "baseline" && profile != "loss_5");
    GameServer server(profile, seed);
    server.run(host, port, logPath);
} catch (const std::exception& e) {
    std::cerr << "Server: " << e.what() << '\n';
    return 1;
}
