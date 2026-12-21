#include "../transport/options.hpp"
#include "measurement.hpp"
#include "delivery.hpp"
#include "../transport/udp.hpp"
#include <chrono>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <thread>
#include <utility>

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using wire::PacketType;

struct Options {
    std::string host = "127.0.0.1";
    uint16_t port = 40000;
    wire::Credentials user{"pilot1", "pulse1"};
    int intervalMs = 1000;
    bool manual = false;
    int maxAttempts = 5;
    std::string series;
};

const char* errorMessage(uint8_t code) {
    switch (static_cast<wire::Error>(code)) {
        case wire::Error::BadCredentials: return "неверный логин или пароль";
        case wire::Error::NoSession:      return "нет сессии, войдите заново";
        case wire::Error::InvalidData:    return "недопустимые параметры команды";
        case wire::Error::OldSequence:    return "повторный или устаревший номер";
        case wire::Error::AccountBusy:    return "логин занят, выберите другого пилота или подождите 30 с";
    }
    return "неизвестная ошибка";
}

class GameClient {
    delivery::Exchange link;
    uint16_t sequence = 0;
    std::optional<wire::State> last;
    int shotsSent = 0;

public:
    explicit GameClient(const Options& cfg)
        : link(udp::endpoint(cfg.host, cfg.port), cfg.maxAttempts) {}

    bool sendCommand(PacketType type, const wire::Bytes& data, delivery::Journal* log = nullptr) {
        std::optional<double> ping;
        const bool reliable = type == PacketType::SHOOT;
        if (reliable && shotsSent++ % 10 == 0) ping = link.probe();
        ++sequence;
        std::cout << '#' << sequence << "  " << std::left << std::setw(9) << wire::name(type);
        if (type == PacketType::SHOOT) std::cout << " " << int(data[0]);
        else std::cout << "  ";
        std::cout << " -> " << std::flush;
        const auto result = link.send({type, sequence, data, reliable});
        if (log) log->write(shotsSent, sequence, result, ping, link.timer());
        const auto& reply = result.reply;
        if (reliable) {
            if (result.ackMs) std::cout << "ACK " << *result.ackMs << " ms  ";
            else std::cout << "failed  ";
        }
        if (!reply) {
            std::cout << (result.ackMs ? "Нет снимка состояния после ACK.\n" :
                          "Нет ответа от сервера. Проверьте адрес и порт.\n");
            last.reset();
            return false;
        }
        if (reply->type == PacketType::ERROR_REPLY && reply->payload.size() == 1) {
            std::cout << "ERROR " << int(reply->payload[0]) << "  "
                      << errorMessage(reply->payload[0]) << '\n';
            return false;
        }
        const auto state = wire::readState(reply->payload);
        if (reply->type != PacketType::STATE || !state) {
            std::cout << "Неверный формат ответа\n";
            return false;
        }
        const auto& p = state->position;
        std::cout << "STATE  (" << p.x << ", " << p.y << ", " << p.z << ")"
                  << "  Выстрелы " << state->shots << "  Очки " << state->personalScore
                  << "  Команда " << state->teamScore;
        if (last && type == PacketType::SHOOT) {
            const auto points = state->personalScore - last->personalScore;
            if (points) std::cout << "  Попадание +" << points;
            else std::cout << "  Промах";
        }
        std::cout << std::endl;
        last = state;
        return !reliable || result.ackMs.has_value();
    }

    int experiment(const std::string& id, int count, const std::string& path) {
        delivery::Journal csv(id, path);
        if (!sendCommand(PacketType::MOVEMENT, wire::movement({2, 1, 0}))) return 1;
        bool ok = true;
        for (int i = 0; i < count; ++i)
            if (!sendCommand(PacketType::SHOOT, {1}, &csv)) ok = false;
        std::cout << "series=" << id << " sent=" << count << " failed=" << link.failed()
                  << " final_rto_ms=" << link.timer().RtoMs() << std::endl;
        return ok ? 0 : (link.failed() ? 2 : 1);
    }

    bool demo(int intervalMs) {
        // На втором рубеже узкий луч промахивается. На третьем помогает широкий.
        const std::vector<std::pair<PacketType, wire::Bytes>> steps{
            {PacketType::MOVEMENT, wire::movement({2, 1, 0})},
            {PacketType::SHOOT, {1}},
            {PacketType::MOVEMENT, wire::movement({3, 1, 1})},
            {PacketType::SHOOT, {1}},
            {PacketType::MOVEMENT, wire::movement({2.75f, 1, 4})},
            {PacketType::SHOOT, {2}}
        };
        bool ok = true;
        auto next = Clock::now();
        for (const auto& step : steps) {
            next += std::chrono::milliseconds(intervalMs);
            std::this_thread::sleep_until(next);
            if (!sendCommand(step.first, step.second)) ok = false;
        }
        return ok;
    }

    void manual(const wire::Credentials& user) {
        std::cout << "Команды: move X Y Z, shoot 1, shoot 2, login, exit\n"
                  << "Координаты от -20 до 20. После 30 с бездействия введите login.\n";
        std::string line, verb, extra;
        while (std::cout << "> " && std::getline(std::cin, line)) {
            std::istringstream input(line);
            if (!(input >> verb)) continue;
            wire::Position pos;
            int weapon;
            if (verb == "exit") break;
            if (verb == "login" && !(input >> extra))
                sendCommand(PacketType::AUTH, wire::auth(user));
            else if (verb == "move" && input >> pos.x >> pos.y >> pos.z && !(input >> extra))
                sendCommand(PacketType::MOVEMENT, wire::movement(pos));
            else if (verb == "shoot" && input >> weapon && !(input >> extra) &&
                     (weapon == 1 || weapon == 2))
                sendCommand(PacketType::SHOOT, {static_cast<uint8_t>(weapon)});
            else
                std::cout << "Пример: move 2 1 0  или  shoot 1\n";
        }
    }
};

int main(int argc, char** argv) try {
    [[maybe_unused]] udp::Runtime runtime;
    Options cfg;
    measurement::Config measure;
    bool latency = false, explicitInterval = false;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "--host") cfg.host = argument(i, argc, argv);
        else if (key == "--port") cfg.port = static_cast<uint16_t>(number(argument(i, argc, argv), 1, 65535));
        else if (key == "--login") cfg.user.login = argument(i, argc, argv);
        else if (key == "--password") cfg.user.password = argument(i, argc, argv);
        else if (key == "--measure") { latency = true; measure.id = argument(i, argc, argv); }
        else if (key == "--reliable") {
            cfg.series = argument(i, argc, argv);
            if (cfg.series.empty()) throw std::invalid_argument("Empty ID");
        }
        else if (key == "--max-attempts") cfg.maxAttempts = number(argument(i, argc, argv), 1, 20);
        else if (key == "--csv") measure.csvPath = argument(i, argc, argv);
        else if (key == "--count") measure.count = number(argument(i, argc, argv), 1, 100000);
        else if (key == "--interval") {
            explicitInterval = true;
            cfg.intervalMs = number(argument(i, argc, argv), 20, 20000);
        }
        else if (key == "--manual") cfg.manual = true;
        else if (key == "--help") {
            std::cout << "client [--host IPv4] [--port N] [--login NAME] [--password PASS]\n"
                      << "       [--interval 20..20000] [--manual] [--max-attempts 1..20]\n"
                      << "client --reliable ID [--count 100] [--csv samples.csv] [--max-attempts 5]\n"
                      << "client --measure ID [--host IPv4] [--port N] [--csv samples.csv]\n"
                      << "       [--count 100] [--interval 200..1000]\n";
            return 0;
        } else throw std::invalid_argument("Unknown option: " + key);
    }
    if (!cfg.series.empty() && (cfg.manual || latency || explicitInterval))
        throw std::invalid_argument("--reliable is sequential and conflicts with --manual/--measure/--interval");
    if (latency) {
        if (cfg.manual) throw std::invalid_argument("--manual conflicts with --measure");
        if (explicitInterval) measure.intervalMs = cfg.intervalMs;
        return measurement::run(measure, udp::endpoint(cfg.host, cfg.port));
    }
    std::cout << "\nОРБИТАЛЬНЫЙ ТИР  |  " << cfg.user.login << "  |  UDP "
              << cfg.host << ':' << cfg.port << "\n"
              << "Мишень (2, 1, 10). Узкий луч даёт 2 очка, широкий — 1.\n\n";
    udp::TimerResolution timer(true);
    GameClient client(cfg);
    if (!client.sendCommand(PacketType::AUTH, wire::auth(cfg.user))) return 1;
    if (!cfg.series.empty()) return client.experiment(cfg.series, measure.count, measure.csvPath);
    if (cfg.manual) client.manual(cfg.user);
    else if (!client.demo(cfg.intervalMs)) return 1;
    std::cout << "\nСеанс завершён.\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "Client: " << e.what() << '\n';
    return 1;
}
