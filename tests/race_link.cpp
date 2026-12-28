#include "race_link.hpp"

#include <cerrno>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {
using boarder::RaceLink;
using boarder::RaceListener;
using namespace std::chrono_literals;
using namespace std::string_view_literals;
constexpr auto loopback = "127.0.0.1";
const auto deadline = std::chrono::steady_clock::now() + 5s;

auto eventually(const char* operation, auto attempt) {
    do {
        if (auto result = attempt()) return result;
        std::this_thread::sleep_for(1ms);
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error(std::string("Race link timed out: ") + operation);
}

RaceLink accept_peer(RaceListener& listener) {
    auto peer = eventually("accept", [&] { return listener.accept(); });
    return std::move(*peer);
}

void expect_message(RaceLink& receiver, RaceLink& sender, std::string_view expected) {
    const auto frame = eventually("receive", [&] {
        sender.flush();
        return receiver.receive();
    });
    if (*frame != expected) throw std::runtime_error("Incorrect race payload or delivery order");
}

void expect_invalid(auto action) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Accepted invalid race connection or payload");
}

void expect_failure(RaceLink& link, std::string_view reason) {
    eventually("read error", [&] {
        std::optional<std::string> frame;
        try {
            frame = link.receive();
        } catch (const std::runtime_error& error) {
            if (!std::string_view(error.what()).contains(reason)) throw;
            return true;
        }
        if (frame) throw std::runtime_error("Unexpected frame instead of an error");
        return false;
    });
}

void two_peers() {
    RaceListener host(loopback, 0, {});
    if (!host.port() || host.accept()) throw std::runtime_error("Invalid initial listener state");
    auto first = RaceLink::connect(loopback, host.port());
    first.send("join");
    auto a = accept_peer(host);
    auto second = RaceLink::connect(loopback, host.port());
    auto b = accept_peer(host);
    if (a.address() != loopback || second.address() != loopback || b.receive())
        throw std::runtime_error("Invalid peer address or input leaked across connections");
    expect_message(a, first, "join");

    const std::string full(boarder::race_message_limit, 'x');
    expect_invalid([&] { first.send({}); });
    expect_invalid([&] { first.send(full + 'x'); });
    first.send("1");
    first.send(full);
    first.send("\0\xff"sv);
    second.send("independent");
    expect_message(b, second, "independent");
    expect_message(a, first, "1");
    expect_message(a, first, full);
    expect_message(a, first, "\0\xff"sv);
    a.send("ready");
    expect_message(first, a, "ready");
    if (!first.flush() || a.receive()) throw std::runtime_error("Unexpected pending race traffic");
}

// An independent TCP writer controls the exact frame boundaries and malformed lengths.
struct RawPeer {
    int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP);

    RawPeer() {
        if (fd < 0) throw std::system_error(errno, std::generic_category(), "Create test peer");
    }
    RawPeer(const RawPeer&) = delete;
    RawPeer& operator=(const RawPeer&) = delete;
    ~RawPeer() { ::close(fd); }

    void connect_to(std::uint16_t port) const {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(port);
        if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0 && errno != EINPROGRESS)
            throw std::system_error(errno, std::generic_category(), "Connect test peer");
    }

    void write(std::string_view bytes) const {
        eventually("write test bytes", [&] {
            const auto n = ::send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL);
            if (n < 0) {
                if (errno == EAGAIN || errno == EINTR) return false;
                throw std::system_error(errno, std::generic_category(), "Write test bytes");
            }
            bytes.remove_prefix(n);
            return bytes.empty();
        });
    }
};

void fragments() {
    RaceListener host(loopback, 0, {});
    RawPeer raw;
    raw.connect_to(host.port());
    auto link = accept_peer(host);
    raw.write("\0"sv);
    if (link.receive()) throw std::runtime_error("Delivered half a header");
    raw.write("\x03" "ab"sv);
    if (link.receive()) throw std::runtime_error("Delivered a partial payload");
    raw.write("c\0\1!"sv);
    if (*eventually("fragmented message", [&] { return link.receive(); }) != "abc" ||
        *eventually("following message", [&] { return link.receive(); }) != "!")
        throw std::runtime_error("Lost framing across reads");

    link.send("\0z"sv);
    char reply[4];
    std::size_t used = 0;
    eventually("read wire header", [&] {
        link.flush();
        const auto n = ::recv(raw.fd, reply + used, sizeof(reply) - used, 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EINTR) return false;
            throw std::system_error(errno, std::generic_category(), "Read test reply");
        }
        used += n;
        return used == sizeof(reply);
    });
    if (std::string_view(reply, used) != "\0\2\0z"sv) throw std::runtime_error("Incorrect frame on TCP stream");
}

void broken_frames() {
    RaceListener host(loopback, 0, {});
    for (auto header : {"\0\0"sv, "\x10\x01"sv}) {
        RawPeer raw;
        raw.connect_to(host.port());
        auto link = accept_peer(host);
        raw.write(header);
        expect_failure(link, "frame length");
    }
    std::optional<RaceLink> peer;
    {
        RawPeer raw;
        raw.connect_to(host.port());
        peer = accept_peer(host);
        raw.write("\0\4hi"sv);
    }
    expect_failure(*peer, "mid-frame");
    {
        RawPeer raw;
        raw.connect_to(host.port());
        peer = accept_peer(host);
        raw.write("\0\1!\0"sv);
    }
    if (*eventually("last complete frame", [&] { return peer->receive(); }) != "!")
        throw std::runtime_error("Lost complete frame before truncated header");
    expect_failure(*peer, "mid-frame");
    {
        auto client = RaceLink::connect(loopback, host.port());
        peer = accept_peer(host);
    }
    expect_failure(*peer, "disconnected");
    eventually("write to disconnected peer", [&] {
        try {
            peer->send("tick");
        } catch (const std::system_error& error) {
            if (error.code().value() != EPIPE && error.code().value() != ECONNRESET) throw;
            return true;
        }
        return false;
    });
}

void truncated_after_full_frame() {
    RaceListener host(loopback, 0, {});
    std::optional<RaceLink> peer;
    const std::string payload(boarder::race_message_limit, 'x');
    const auto length = htons(static_cast<std::uint16_t>(payload.size()));
    const std::string_view header(reinterpret_cast<const char*>(&length), sizeof(length));
    {
        RawPeer raw;
        raw.connect_to(host.port());
        peer = accept_peer(host);
        // Offset the maximum-sized frame within the receive buffer, then
        // leave its successor one byte short. Stale bytes cannot complete it.
        raw.write("\0\1!"sv);
        raw.write(header);
        raw.write(payload);
        raw.write(header);
        raw.write(std::string_view(payload).substr(1));
    }
    if (*eventually("leading frame", [&] { return peer->receive(); }) != "!" ||
        *eventually("maximum frame before EOF", [&] { return peer->receive(); }) != payload)
        throw std::runtime_error("Truncation damaged the preceding maximum frame");
    expect_failure(*peer, "mid-frame");

    auto fresh = RaceLink::connect(loopback, host.port());
    peer = accept_peer(host);
    fresh.send("new");
    expect_message(*peer, fresh, "new");
}

void refused_connection() {
    // Keep a loopback port bound but not listening so no other test can claim it.
    RawPeer reserved;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof(address);
    if (::bind(reserved.fd, reinterpret_cast<sockaddr*>(&address), size) < 0 ||
        ::getsockname(reserved.fd, reinterpret_cast<sockaddr*>(&address), &size) < 0)
        throw std::system_error(errno, std::generic_category(), "Reserve closed test port");
    for (bool reading : {false, true}) {
        try {
            auto link = RaceLink::connect(loopback, ntohs(address.sin_port));
            eventually("connection refusal", [&] {
                return reading ? link.receive().has_value() : link.flush();
            });
        } catch (const std::system_error& error) {
            if (error.code().value() != ECONNREFUSED) throw;
            continue;
        }
        throw std::runtime_error("Reported success connecting to a closed port");
    }
}

void private_race() {
    expect_invalid([] { RaceListener host(loopback, 0, {loopback, "localhost"}); });
    expect_invalid([] { RaceListener host(loopback, 0, {std::string("127.0.0.1\0x"sv)}); });
    RaceListener host(loopback, 0, {loopback});
    expect_invalid([&] { RaceLink::connect("localhost", host.port()); });
    expect_invalid([&] { RaceLink::connect("::ffff:127.0.0.1", host.port()); });
    RawPeer denied;
    sockaddr_in source{};
    source.sin_family = AF_INET;
    source.sin_addr.s_addr = htonl(INADDR_LOOPBACK + 1);
    if (::bind(denied.fd, reinterpret_cast<sockaddr*>(&source), sizeof(source)) < 0)
        throw std::system_error(errno, std::generic_category(), "Bind second loopback address");
    denied.connect_to(host.port());
    eventually("reject unlisted peer", [&] {
        if (host.accept()) throw std::runtime_error("Private host admitted an unlisted peer");
        char byte;
        const auto n = ::recv(denied.fd, &byte, 1, 0);
        if (n < 0 && errno != EAGAIN && errno != EINTR && errno != ECONNRESET)
            throw std::system_error(errno, std::generic_category(), "Check private rejection");
        return n == 0 || (n < 0 && errno == ECONNRESET);
    });
    auto allowed = RaceLink::connect(loopback, host.port());
    auto peer = accept_peer(host);
    allowed.send("allowed");
    expect_message(peer, allowed, "allowed");
}

void ipv6() {
    std::optional<RaceListener> host;
    try {
        host.emplace("::1", 0, std::vector<std::string>{"0:0:0:0:0:0:0:1"});
    } catch (const std::system_error& error) {
        if (error.code().value() != EAFNOSUPPORT && error.code().value() != EADDRNOTAVAIL) throw;
        std::cout << "IPv6 loopback unavailable: " << error.what() << '\n';
        return;
    }
    auto client = RaceLink::connect("0:0:0:0:0:0:0:1", host->port());
    auto peer = accept_peer(*host);
    if (client.address() != "::1" || peer.address() != "::1") throw std::runtime_error("Noncanonical IPv6 peer");
    peer.send("IPv6");
    expect_message(client, peer, "IPv6");
}
} // namespace

int main() try {
    two_peers();
    fragments();
    broken_frames();
    truncated_after_full_frame();
    refused_connection();
    private_race();
    ipv6();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
