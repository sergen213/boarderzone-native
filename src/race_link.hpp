#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace boarder {
inline constexpr std::uint16_t default_race_port = 27999;
inline constexpr unsigned race_protocol = 18;
inline constexpr unsigned max_race_players = 8;
inline constexpr unsigned race_message_limit = 4096;

// A nonblocking connection. Each message has a two-byte big-endian length.
// End of stream and transport errors throw; partial frames stay buffered.
class RaceLink {
public:
    static RaceLink connect(std::string_view address, std::uint16_t port);
    RaceLink(RaceLink&&) noexcept;
    RaceLink& operator=(RaceLink&&) noexcept;
    ~RaceLink();
    std::string address() const;
    void send(std::string_view message);
    std::optional<std::string> receive();
    bool flush(); // true iff all queued bytes have been handed to the kernel
private:
    friend class RaceListener;
    struct Data;
    explicit RaceLink(std::unique_ptr<Data> data);
    std::unique_ptr<Data> data_;
};

class RaceListener {
public:
    // With a nonempty allowlist, only the listed numeric IPs may participate.
    RaceListener(std::string_view address, std::uint16_t port, const std::vector<std::string>& allowlist);
    ~RaceListener();
    std::uint16_t port() const;
    std::optional<RaceLink> accept();
private:
    struct Data;
    std::unique_ptr<Data> data_;
};

struct ListedRace {
    std::string address;
    std::uint16_t port;
    std::string host, course;
    unsigned players, capacity;
};

// LAN discovery is opt-in, independent of the stream and disabled for private races.
class RaceBeacon {
public:
    RaceBeacon(std::string_view bind_address, std::uint16_t port);
    ~RaceBeacon();
    void announce(const ListedRace& race);
private:
    struct Data;
    std::unique_ptr<Data> data_;
};
std::vector<ListedRace> discover_races(std::string_view destination, std::uint16_t port, unsigned wait_ms);
} // namespace boarder
