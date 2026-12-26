#include "race_link.hpp"
#include "race_messages.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <system_error>

#include <arpa/inet.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>

namespace boarder {
namespace {
// BZL? / BZL!, version, opaque 8-byte challenge. Queries are padded with
// zeros so a single reply never amplifies its request. Replies carry four
// single-byte fields, then the UTF-8 host and course key without terminators.
using Packet = std::array<unsigned char, 128>;
constexpr Packet query_header{'B', 'Z', 'L', '?', race_protocol};
constexpr std::size_t challenge = 5, challenge_size = 8;
constexpr std::size_t header_size = challenge + challenge_size;
constexpr std::size_t players = header_size, capacity = players + 1;
constexpr std::size_t host_size = capacity + 1, course_size = host_size + 1, text = course_size + 1;

bool valid_listing(std::string_view host, std::string_view course, unsigned occupied, unsigned seats) {
    return seats >= 2 && seats <= max_race_players && occupied >= 1 && occupied <= seats &&
           host.size() <= query_header.size() - text && course.size() <= query_header.size() - text - host.size() &&
           valid_race_name(host) && valid_race_course(course);
}

[[noreturn]] void socket_error(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

struct Endpoint {
    sockaddr_storage storage{};
    socklen_t size = sizeof(storage);

    sockaddr* address() { return reinterpret_cast<sockaddr*>(&storage); }
    const sockaddr_in& ipv4() const { return reinterpret_cast<const sockaddr_in&>(storage); }
    const sockaddr_in6& ipv6() const { return reinterpret_cast<const sockaddr_in6&>(storage); }

    std::uint16_t port() const {
        return ntohs(storage.ss_family == AF_INET ? ipv4().sin_port : ipv6().sin6_port);
    }
    std::string_view format(char (&buffer)[INET6_ADDRSTRLEN]) const {
        const void* ip = storage.ss_family == AF_INET ? static_cast<const void*>(&ipv4().sin_addr) : &ipv6().sin6_addr;
        if (!inet_ntop(storage.ss_family, ip, buffer, sizeof(buffer))) socket_error("Format race address");
        return buffer;
    }
};

Endpoint endpoint(std::string_view address, std::uint16_t port, bool binding) {
    if (port == 0 || address.empty() || address.size() >= INET6_ADDRSTRLEN || address.contains('\0'))
        throw std::runtime_error("Race discovery needs a numeric address and nonzero port");
    char host[INET6_ADDRSTRLEN]{};
    std::memcpy(host, address.data(), address.size());
    Endpoint result;
    sockaddr_in v4{};
    sockaddr_in6 v6{};
    if (inet_pton(AF_INET, host, &v4.sin_addr) == 1) {
        const auto ip = ntohl(v4.sin_addr.s_addr);
        if (IN_MULTICAST(ip) || (binding ? ip == INADDR_BROADCAST : ip == INADDR_ANY))
            throw std::runtime_error("Invalid IPv4 address for race discovery");
        v4.sin_family = AF_INET;
        v4.sin_port = htons(port);
        result.size = sizeof(v4);
        std::memcpy(&result.storage, &v4, result.size);
    } else if (inet_pton(AF_INET6, host, &v6.sin6_addr) == 1 && !IN6_IS_ADDR_MULTICAST(&v6.sin6_addr) &&
               !IN6_IS_ADDR_V4MAPPED(&v6.sin6_addr) && (binding || !IN6_IS_ADDR_UNSPECIFIED(&v6.sin6_addr))) {
        v6.sin6_family = AF_INET6;
        v6.sin6_port = htons(port);
        result.size = sizeof(v6);
        std::memcpy(&result.storage, &v6, result.size);
    } else {
        throw std::runtime_error("Expected a numeric IPv4 or IPv6 race address");
    }
    return result;
}

struct DatagramSocket {
    int fd;
    explicit DatagramSocket(int family) : fd(socket(family, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)) {
        if (fd < 0) socket_error("Open race discovery socket");
    }
    ~DatagramSocket() { close(fd); }
    DatagramSocket(const DatagramSocket&) = delete;
    DatagramSocket& operator=(const DatagramSocket&) = delete;

    void enable(int level, int option) const {
        const int yes = 1;
        if (setsockopt(fd, level, option, &yes, sizeof(yes)) < 0) socket_error("Configure race discovery socket");
    }
    ssize_t receive(Packet& packet, Endpoint& sender) const {
        // On Linux MSG_TRUNC returns the full datagram length, even when oversized.
        return recvfrom(fd, packet.data(), packet.size(), MSG_TRUNC, sender.address(), &sender.size);
    }
};
} // namespace

struct RaceBeacon::Data {
    DatagramSocket socket;
    std::uint16_t port;
    explicit Data(Endpoint local) : socket(local.storage.ss_family), port(local.port()) {
        if (local.storage.ss_family == AF_INET6) socket.enable(IPPROTO_IPV6, IPV6_V6ONLY);
        if (bind(socket.fd, local.address(), local.size) < 0) socket_error("Bind race beacon");
    }
};

RaceBeacon::RaceBeacon(std::string_view address, std::uint16_t port)
    : data_(std::make_unique<Data>(endpoint(address, port, true))) {}
RaceBeacon::~RaceBeacon() = default;

void RaceBeacon::announce(const ListedRace& race) {
    Packet packet;
    for (unsigned received = 0; received < 8; ++received) {
        Endpoint sender;
        const auto size = data_->socket.receive(packet, sender);
        if (size < 0) return; // Best effort: no backlog or delivery error can stall the race.
        if (size != static_cast<ssize_t>(packet.size()) || sender.port() == 0 ||
            std::memcmp(packet.data(), query_header.data(), challenge) != 0 ||
            !std::all_of(packet.begin() + header_size, packet.end(), [](auto byte) { return byte == 0; })) continue;
        if (race.port != data_->port || !valid_listing(race.host, race.course, race.players, race.capacity)) continue;
        packet[3] = '!';
        packet[players] = static_cast<unsigned char>(race.players);
        packet[capacity] = static_cast<unsigned char>(race.capacity);
        packet[host_size] = static_cast<unsigned char>(race.host.size());
        packet[course_size] = static_cast<unsigned char>(race.course.size());
        std::memcpy(packet.data() + text, race.host.data(), race.host.size());
        std::memcpy(packet.data() + text + race.host.size(), race.course.data(), race.course.size());
        sendto(data_->socket.fd, packet.data(), text + race.host.size() + race.course.size(), 0,
               sender.address(), sender.size);
    }
}

std::vector<ListedRace> discover_races(std::string_view destination, std::uint16_t port, unsigned wait_ms) {
    using namespace std::chrono;
    if (wait_ms > 5000) throw std::runtime_error("Race discovery wait exceeds five seconds");
    auto target = endpoint(destination, port, false);
    DatagramSocket socket(target.storage.ss_family);
    if (target.storage.ss_family == AF_INET6) socket.enable(IPPROTO_IPV6, IPV6_V6ONLY);
    Packet query = query_header;
    const auto count = getrandom(query.data() + challenge, challenge_size, GRND_NONBLOCK);
    if (count < 0) socket_error("Generate race discovery challenge");
    if (count != static_cast<ssize_t>(challenge_size)) throw std::runtime_error("Incomplete race discovery challenge");
    auto send_query = [&] { return sendto(socket.fd, query.data(), query.size(), 0, target.address(), target.size); };
    // The kernel knows the interface netmask, including directed broadcasts
    // that do not end in .255. Only broadcasts may have multiple responders.
    const bool broadcast = send_query() < 0;
    if (broadcast) {
        if (target.storage.ss_family != AF_INET || errno != EACCES) socket_error("Send race query");
        socket.enable(SOL_SOCKET, SO_BROADCAST);
        if (send_query() < 0) socket_error("Send race broadcast");
    }
    query[3] = '!';
    std::vector<ListedRace> results;
    const auto deadline = steady_clock::now() + milliseconds(wait_ms);
    pollfd incoming{socket.fd, POLLIN, 0};
    for (unsigned attempt = 0; attempt < 256 && results.size() < 64; ++attempt) {
        const auto remaining = ceil<milliseconds>(deadline - steady_clock::now()).count();
        if (remaining <= 0) break;
        const auto ready = poll(&incoming, 1, static_cast<int>(remaining));
        if (ready < 0) {
            if (errno == EINTR) continue;
            socket_error("Wait for race listings");
        }
        if (ready == 0) break;
        Endpoint sender;
        Packet packet;
        const auto size = socket.receive(packet, sender);
        if (size < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            socket_error("Receive race listing");
        }
        if (size < static_cast<ssize_t>(text) || size > static_cast<ssize_t>(packet.size()) ||
            sender.port() != port || std::memcmp(packet.data(), query.data(), header_size) != 0 ||
            static_cast<std::size_t>(size) != text + packet[host_size] + packet[course_size]) continue;
        const std::string_view host(reinterpret_cast<const char*>(packet.data() + text), packet[host_size]);
        const std::string_view course(host.data() + host.size(), packet[course_size]);
        if (!valid_listing(host, course, packet[players], packet[capacity])) continue;
        char buffer[INET6_ADDRSTRLEN], expected[INET6_ADDRSTRLEN];
        const auto address = sender.format(buffer);
        if (!broadcast && address != target.format(expected)) continue;
        if (std::ranges::any_of(results, [&](const ListedRace& race) { return race.address == address; })) continue;
        results.push_back({std::string(address), port, std::string(host), std::string(course),
                           packet[players], packet[capacity]});
        if (!broadcast) break;
    }
    return results;
}
} // namespace boarder
