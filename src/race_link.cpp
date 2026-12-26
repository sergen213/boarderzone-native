#include "race_link.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <system_error>
#include <utility>

#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace boarder {
namespace {
constexpr int socket_flags = SOCK_NONBLOCK | SOCK_CLOEXEC;
constexpr std::size_t queue_limit = 64 * 1024;

[[noreturn]] void socket_error(const char* operation, int error = errno) {
    throw std::system_error(error, std::generic_category(), operation);
}

bool would_wait(int error) {
    return error == EAGAIN || error == EWOULDBLOCK || error == EINTR;
}

struct Socket {
    int fd;

    explicit Socket(int descriptor) : fd(descriptor) {}
    Socket(Socket&& other) noexcept : fd(std::exchange(other.fd, -1)) {}
    ~Socket() { if (fd >= 0) ::close(fd); }

    void enable(int level, int option, const char* operation) const {
        const int on = 1;
        if (::setsockopt(fd, level, option, &on, sizeof(on)) < 0) socket_error(operation);
    }
};

Socket open_socket(int family) {
    Socket socket(::socket(family, SOCK_STREAM | socket_flags, IPPROTO_TCP));
    if (socket.fd < 0) socket_error("Open race socket");
    if (family == AF_INET6) socket.enable(IPPROTO_IPV6, IPV6_V6ONLY, "Set IPv6-only race socket");
    return socket;
}

struct Endpoint {
    sockaddr_storage storage{};
    socklen_t size = sizeof(storage);

    sockaddr* address() { return reinterpret_cast<sockaddr*>(&storage); }
    sockaddr_in& ipv4() { return reinterpret_cast<sockaddr_in&>(storage); }
    sockaddr_in6& ipv6() { return reinterpret_cast<sockaddr_in6&>(storage); }

    std::string host() {
        char text[INET6_ADDRSTRLEN];
        const void* ip = storage.ss_family == AF_INET ? static_cast<void*>(&ipv4().sin_addr) : &ipv6().sin6_addr;
        if (!::inet_ntop(storage.ss_family, ip, text, sizeof(text))) socket_error("Read race peer address");
        return text;
    }
};

Endpoint parse_endpoint(std::string_view host, std::uint16_t port) {
    char text[INET6_ADDRSTRLEN];
    if (host.empty() || host.size() >= sizeof(text) || host.contains('\0'))
        throw std::invalid_argument("Expected a numeric race IP address");
    host.copy(text, host.size());
    text[host.size()] = '\0';

    Endpoint endpoint;
    if (::inet_pton(AF_INET, text, &endpoint.ipv4().sin_addr) == 1) {
        endpoint.size = sizeof(sockaddr_in);
        endpoint.ipv4().sin_family = AF_INET;
        endpoint.ipv4().sin_port = htons(port);
    } else if (::inet_pton(AF_INET6, text, &endpoint.ipv6().sin6_addr) == 1) {
        if (IN6_IS_ADDR_V4MAPPED(&endpoint.ipv6().sin6_addr))
            throw std::invalid_argument("Use a plain IPv4 race address instead of an IPv4-mapped IPv6 address");
        endpoint.size = sizeof(sockaddr_in6);
        endpoint.ipv6().sin6_family = AF_INET6;
        endpoint.ipv6().sin6_port = htons(port);
    } else {
        throw std::invalid_argument(std::string("Invalid numeric race IP address: ") + text);
    }
    return endpoint;
}
} // namespace

struct RaceLink::Data {
    Socket socket;
    std::string peer;
    bool connecting = false;
    std::string pending;
    std::size_t sent = 0;
    char input[race_message_limit + 2];
    std::size_t begin = 0, end = 0;

    Data(Socket connection, std::string address) : socket(std::move(connection)), peer(std::move(address)) {
        socket.enable(IPPROTO_TCP, TCP_NODELAY, "Set TCP_NODELAY on race connection");
    }

    bool connected() {
        if (!connecting) return true;
        pollfd event{socket.fd, POLLOUT, 0};
        const int result = ::poll(&event, 1, 0);
        if (result < 0 && errno != EINTR) socket_error("Poll race connection");
        if (result <= 0) return false;
        int error = 0;
        socklen_t size = sizeof(error);
        if (::getsockopt(socket.fd, SOL_SOCKET, SO_ERROR, &error, &size) < 0)
            socket_error("Read race connection status");
        if (error) socket_error("Connect to race host", error);
        connecting = false;
        return true;
    }

    std::optional<std::string> next_frame() {
        if (end - begin < 2) return std::nullopt;
        std::uint16_t header;
        std::memcpy(&header, input + begin, sizeof(header));
        const std::size_t length = ntohs(header);
        if (!length || length > race_message_limit)
            throw std::runtime_error("Invalid race frame length: " + std::to_string(length));
        if (end - begin < length + 2) return std::nullopt;
        std::string message(input + begin + 2, length);
        begin += length + 2;
        if (begin == end) begin = end = 0;
        return message;
    }
};

RaceLink::RaceLink(std::unique_ptr<Data> data) : data_(std::move(data)) {}
RaceLink::RaceLink(RaceLink&&) noexcept = default;
RaceLink& RaceLink::operator=(RaceLink&&) noexcept = default;
RaceLink::~RaceLink() = default;

RaceLink RaceLink::connect(std::string_view address, std::uint16_t port) {
    if (!port) throw std::invalid_argument("A race host port must be nonzero");
    auto endpoint = parse_endpoint(address, port);
    auto data = std::make_unique<Data>(open_socket(endpoint.storage.ss_family), endpoint.host());
    if (::connect(data->socket.fd, endpoint.address(), endpoint.size) < 0) {
        if (errno != EINPROGRESS) socket_error("Connect to race host");
        data->connecting = true;
    }
    return RaceLink(std::move(data));
}

std::string RaceLink::address() const { return data_->peer; }

bool RaceLink::flush() {
    auto& d = *data_;
    if (!d.connected()) return false;
    if (d.pending.empty()) return true;
    const auto count = ::send(d.socket.fd, d.pending.data() + d.sent, d.pending.size() - d.sent, MSG_NOSIGNAL);
    if (count < 0) {
        if (would_wait(errno)) return false;
        socket_error("Flush race connection");
    }
    d.sent += count;
    if (d.sent != d.pending.size()) return false;
    d.pending.clear();
    d.sent = 0;
    return true;
}

void RaceLink::send(std::string_view message) {
    if (message.empty() || message.size() > race_message_limit)
        throw std::invalid_argument("Invalid outgoing race frame length: " + std::to_string(message.size()));
    auto& d = *data_;
    std::uint16_t header = htons(static_cast<std::uint16_t>(message.size()));
    std::size_t written = 0;
    // Normally neither header nor payload needs a trip through a user-space queue.
    if (flush()) {
        iovec chunks[] = {{&header, sizeof(header)}, {const_cast<char*>(message.data()), message.size()}};
        msghdr frame{};
        frame.msg_iov = chunks;
        frame.msg_iovlen = 2;
        const auto count = ::sendmsg(d.socket.fd, &frame, MSG_NOSIGNAL);
        if (count < 0) {
            if (!would_wait(errno)) socket_error("Send race frame");
        } else {
            written = count;
            if (written == message.size() + 2) return;
        }
    }

    const auto remaining = message.size() + 2 - written;
    if (d.pending.size() - d.sent + remaining > queue_limit)
        throw std::runtime_error("Race peer is not keeping up: send queue exceeds 64 KiB");
    if (d.pending.size() + remaining > queue_limit) {
        d.pending.erase(0, d.sent);
        d.sent = 0;
    }
    if (written < 2) d.pending.append(reinterpret_cast<const char*>(&header) + written, 2 - written);
    else message.remove_prefix(written - 2);
    d.pending.append(message);
}

std::optional<std::string> RaceLink::receive() {
    auto& d = *data_;
    if (auto frame = d.next_frame()) return frame;
    flush();
    if (d.connecting) return std::nullopt;
    // Compact only an incomplete frame at the end of a full buffer.
    if (d.end == sizeof(d.input)) {
        d.end -= d.begin;
        std::memmove(d.input, d.input + d.begin, d.end);
        d.begin = 0;
    }
    const auto count = ::recv(d.socket.fd, d.input + d.end, sizeof(d.input) - d.end, 0);
    if (count < 0) {
        if (would_wait(errno)) return std::nullopt;
        socket_error("Receive race frame");
    }
    if (!count) throw std::runtime_error(d.end == d.begin ? "Race peer disconnected" : "Race peer disconnected mid-frame");
    d.end += count;
    return d.next_frame();
}

struct RaceListener::Data {
    Socket socket;
    std::uint16_t port;
    std::vector<std::string> allowed;

    explicit Data(int family) : socket(open_socket(family)) {}
};

RaceListener::RaceListener(std::string_view address, std::uint16_t port, const std::vector<std::string>& allowlist) {
    auto endpoint = parse_endpoint(address, port);
    data_ = std::make_unique<Data>(endpoint.storage.ss_family);
    data_->allowed.reserve(allowlist.size());
    for (const auto& ip : allowlist) data_->allowed.push_back(parse_endpoint(ip, 0).host());
    data_->socket.enable(SOL_SOCKET, SO_REUSEADDR, "Set race listener address reuse");
    const int fd = data_->socket.fd;
    if (::bind(fd, endpoint.address(), endpoint.size) < 0) socket_error("Bind race listener");
    if (::listen(fd, max_race_players) < 0) socket_error("Listen for race peers");
    if (::getsockname(fd, endpoint.address(), &endpoint.size) < 0) socket_error("Read race listener port");
    data_->port = ntohs(endpoint.storage.ss_family == AF_INET ? endpoint.ipv4().sin_port : endpoint.ipv6().sin6_port);
}

RaceListener::~RaceListener() = default;
std::uint16_t RaceListener::port() const { return data_->port; }

std::optional<RaceLink> RaceListener::accept() {
    // Skip rejected peers without letting a stream of them monopolize a tick.
    for (unsigned attempt = 0; attempt < max_race_players; ++attempt) {
        Endpoint peer;
        Socket socket(::accept4(data_->socket.fd, peer.address(), &peer.size, socket_flags));
        if (socket.fd < 0) {
            if (would_wait(errno)) return std::nullopt;
            if (errno == ECONNABORTED || errno == EPROTO || errno == ENETDOWN || errno == ENOPROTOOPT ||
                errno == EHOSTDOWN || errno == ENONET || errno == EHOSTUNREACH || errno == EOPNOTSUPP ||
                errno == ENETUNREACH) continue;
            socket_error("Accept race peer");
        }
        auto host = peer.host();
        if (!data_->allowed.empty() && !std::ranges::contains(data_->allowed, host)) continue;
        return RaceLink(std::make_unique<RaceLink::Data>(std::move(socket), std::move(host)));
    }
    return std::nullopt;
}
} // namespace boarder
