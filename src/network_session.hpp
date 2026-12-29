#pragma once
#include "race_messages.hpp"
#include "installation.hpp"
#include <stdexcept>

namespace boarder {
struct NetworkNameReserved : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct NetworkOptions {
    bool host = false, advertise = false;
    std::string address = "127.0.0.1";
    std::uint16_t port = default_race_port;
    std::vector<std::string> allowlist;
    Racer rider;
    RaceRules rules; // host sets course, weather, capacity, rounds and ticks
    bool live_room = false;
};

class NetworkSession {
public:
    NetworkSession(const Installation& game, const NetworkOptions& options);
    ~NetworkSession();
    std::uint16_t port() const;
    // Pump on the UI thread. Until the host responds a guest has no seats.
    const LobbyState& lobby() const;
    bool poll_lobby(); // true once loading begins; do not poll beyond that
    void ready(bool value);
    bool can_start() const; // host, at least two players, everyone ready
    void start(); // Host only; stays in the lobby if current traffic invalidates the ready roster.
    void select_course(std::string course, std::string weather); // Live host in the lobby.
    // End a confirmed live round. Totals still use that round's frozen lanes.
    void return_to_lobby(const std::array<unsigned, max_race_players>& totals);

    void loaded(std::uint32_t checksum);
    bool racing(); // Pump the load barrier or race traffic without committing a field tick; throws on losing the last peer.
    void request_pause(bool value); // Vote while racing; only the host acknowledges shared transitions.
    bool paused() const;
    bool can_submit() const;
    unsigned next_input() const;
    void submit(RiderInput input);
    std::optional<FieldTick> advance();
    static constexpr unsigned check_interval = 200;
    void check(std::uint32_t checksum);
    void finish(std::uint32_t checksum);
    bool confirmed(); // Wait for matching final results; throws if no peer remains to confirm.
    bool has_opponent() const;
private:
    struct Data;
    std::unique_ptr<Data> data_;
};
} // namespace boarder
