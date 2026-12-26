#include "race_link.hpp"

#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <future>
#include <iostream>
#include <stdexcept>
#include <system_error>
#include <thread>

#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {
using namespace boarder;
constexpr auto loopback = "127.0.0.1";
constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";

void require(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

void malformed_queries(RaceBeacon& beacon, const ListedRace& race);

// The TCP listener reserves an ephemeral race port. A different process may
// already occupy the corresponding UDP port; only retry that specific conflict.
void round_trip(const char* address) {
    for (unsigned attempt = 0; ; ++attempt) {
        RaceListener listener(address, 0, {});
        const ListedRace race{"192.0.2.50", listener.port(), "Léa", course, 2, 4};
        try {
            RaceBeacon beacon(address, listener.port());
            if (std::string_view(address) == loopback) malformed_queries(beacon, race);
            std::jthread host([&](std::stop_token stop) {
                while (!stop.stop_requested()) {
                    beacon.announce(race);
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            });
            const auto found = discover_races(address, listener.port(), 1500);
            require(found.size() == 1, "Race not discovered exactly once");
            const auto& listing = found.front();
            require(listing.address == address && listing.port == listener.port(), "Wrong discovery endpoint");
            require(listing.host == race.host && listing.course == race.course && listing.players == 2 &&
                    listing.capacity == 4, "Incorrect public race details");
            return;
        } catch (const std::system_error& error) {
            if (error.code().value() != EADDRINUSE || attempt == 3) throw;
        }
    }
}

struct LoopbackSocket {
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    ~LoopbackSocket() { close(fd); }

    std::uint16_t bind_port() const {
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof(local);
        require(bind(fd, reinterpret_cast<sockaddr*>(&local), size) == 0 &&
                getsockname(fd, reinterpret_cast<sockaddr*>(&local), &size) == 0, "Cannot bind loopback UDP");
        return ntohs(local.sin_port);
    }
};

void malformed_queries(RaceBeacon& beacon, const ListedRace& race) {
    LoopbackSocket probe;
    sockaddr_in target{};
    target.sin_family = AF_INET;
    target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    target.sin_port = htons(race.port);
    std::array<char, 129> query{'B', 'Z', 'L', '?', race_protocol};
    auto send = [&](std::size_t size) {
        require(sendto(probe.fd, query.data(), size, 0, reinterpret_cast<sockaddr*>(&target), sizeof(target))
                    == static_cast<ssize_t>(size), "Cannot send loopback discovery query");
    };
    send(127);
    send(129);
    for (unsigned index : {0, 3, 4, 127}) {
        ++query[index];
        send(128);
        --query[index];
    }
    query[4] = 2;
    send(128);
    query[4] = race_protocol;
    query[5] = 'X';
    send(128);
    pollfd readable{probe.fd, POLLIN, 0};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    do {
        beacon.announce(race);
        if (poll(&readable, 1, 1) == 1) break;
    } while (std::chrono::steady_clock::now() < deadline);
    std::array<char, 128> reply;
    const auto size = recv(probe.fd, reply.data(), reply.size(), MSG_TRUNC);
    require(size >= 17 && size <= 128 && reply[4] == race_protocol && reply[5] == 'X',
            "Answered incompatible query or amplified discovery");
    require(recv(probe.fd, reply.data(), reply.size(), 0) < 0 && errno == EAGAIN, "Unexpected extra reply");
}

void malformed_replies() {
    LoopbackSocket server;
    const auto port = server.bind_port();
    auto discovery = std::async(std::launch::async, [port] { return discover_races(loopback, port, 1500); });
    pollfd readable{server.fd, POLLIN, 0};
    require(poll(&readable, 1, 1500) == 1, "No local discovery query");
    std::array<char, 128> query;
    sockaddr_in client{};
    socklen_t size = sizeof(client);
    require(recvfrom(server.fd, query.data(), query.size(), MSG_TRUNC, reinterpret_cast<sockaddr*>(&client), &size)
                == static_cast<ssize_t>(query.size()), "Wrong discovery request size");
    auto send = [&](int fd, const std::string& bytes) {
        require(sendto(fd, bytes.data(), bytes.size(), 0, reinterpret_cast<sockaddr*>(&client), size)
                    == static_cast<ssize_t>(bytes.size()), "Cannot send local listing");
    };
    std::string listing(query.data(), 13); // Preserve the random challenge.
    listing[3] = '!';
    listing += std::string{1, 4, 3, static_cast<char>(std::strlen(course))};
    listing += "Bad";
    listing += course;
    LoopbackSocket wrong_port;
    send(wrong_port.fd, listing);
    listing[4] = 2;
    send(server.fd, listing);
    listing[4] = race_protocol;
    for (unsigned index : {0, 4, 5, 13, 14, 15, 16, 20}) {
        auto corrupt = listing;
        corrupt[index] ^= static_cast<char>(0x80);
        send(server.fd, corrupt);
    }
    send(server.fd, listing + "extra");
    send(server.fd, listing.substr(0, listing.size() - 1));
    send(server.fd, listing + std::string(128, 'x'));
    for (char invalid : {'\n', '<', static_cast<char>(0xc0)}) {
        listing[17] = invalid;
        send(server.fd, listing);
    }
    listing.replace(17, 3, "Bob");
    send(server.fd, listing);
    send(server.fd, listing);
    const auto found = discovery.get();
    require(found.size() == 1 && found.front().host == "Bob", "Accepted corrupt, stale or duplicate listing");
}
} // namespace

int main() {
    try {
        round_trip(loopback);
        malformed_replies();
        try { round_trip("::1"); }
        catch (const std::system_error& error) {
            if (error.code().value() != EAFNOSUPPORT && error.code().value() != EADDRNOTAVAIL) throw;
            std::cout << "IPv6 loopback unavailable: " << error.what() << '\n';
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
