#include "network_session.hpp"
#include "roster_items.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>

namespace boarder {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
// Keep a small fixed window of commands in flight. No client sends poses,
// lap times or finish flags. Only the host assigns a tick to the whole field.
constexpr unsigned window = 8;
constexpr auto name_reserved = "Player name already in use";

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Peer {
    std::optional<RaceLink> link;
    std::optional<LobbySeat> seat;
    Clock::time_point last_message = Clock::now();
    std::array<RiderInput, window> inputs{};
    unsigned next = 0;
    bool loaded = false, done = false;

    explicit Peer(RaceLink stream) : link(std::move(stream)) {}

    void reject(const char* reason) {
        try {
            link->send(encode_message(RaceError{reason}));
            link->flush();
        } catch (const std::runtime_error&) {
            // A closed connection cannot be notified of its rejection.
        }
        link.reset();
    }
};
} // namespace

struct NetworkSession::Data {
    const Installation& game;
    NetworkOptions options;
    LobbyState lobby;
    std::optional<RaceListener> listener;
    std::optional<RaceBeacon> beacon;
    std::vector<Peer> peers;
    std::optional<RaceLink> server;
    Clock::time_point progress = Clock::now();
    bool loading = false, started = false, close_sent = false;
    std::uint8_t disconnected = 0;
    unsigned tick = 0, submitted = 0;
    std::array<RiderInput, window> inputs{};
    std::uint32_t checksum = 0;
    bool expect_check = false;

    Data(const Installation& installation, const NetworkOptions& settings) : game(installation), options(settings) {
        const auto edition = game_edition(game);
        const auto join = encode_message(JoinRace{edition, options.rider});
        validate(options.rider);
        if (options.host) {
            options.rules.edition = edition;
            lobby = {options.rules, {{options.rider, false}}, 0};
            encode_message(lobby);
            game.require(options.rules.course);
            require(!options.advertise || options.allowlist.empty(), "A private session cannot advertise");
            listener.emplace(options.address, options.port, options.allowlist);
            options.port = listener->port();
            if (options.advertise) beacon.emplace(options.address, options.port);
        } else {
            require(options.allowlist.empty() && !options.advertise, "Only the host controls access to a race");
            server.emplace(RaceLink::connect(options.address, options.port));
            server->send(join);
        }
    }

    void validate(const Racer& rider) const {
        require(std::ranges::contains(playable_riders, roster_item_id(rider.player)), "Select a playable network rider");
        game.require(rider.player);
        game.require(rider.board);
    }

    std::optional<RaceMessage> receive_server(Clock::duration timeout) {
        server->flush();
        auto packet = server->receive();
        if (!packet) {
            require(Clock::now() - progress < timeout, "Network race host timed out");
            return std::nullopt;
        }
        progress = Clock::now();
        auto message = decode_message(*packet);
        if (auto error = std::get_if<RaceError>(&message)) {
            const auto reason = "Race rejected: " + error->reason;
            if (error->reason == name_reserved) throw NetworkNameReserved(reason);
            throw std::runtime_error(reason);
        }
        return message;
    }

    void publish() {
        // Only unassigned seats may be compacted. Once loading starts lane
        // numbers are stable until the very last rematch, even after a drop.
        for (;;) {
            std::erase_if(peers, [](const Peer& peer) { return !peer.link; });
            lobby.seats.resize(1);
            for (const auto& peer : peers) if (peer.seat) lobby.seats.push_back(*peer.seat);
            unsigned lane = 0;
            bool changed = false;
            for (auto& peer : peers) {
                if (!peer.seat) continue;
                lobby.local_lane = ++lane;
                try {
                    peer.link->send(encode_message(lobby));
                } catch (const std::runtime_error&) {
                    peer.link.reset();
                    changed = true;
                }
            }
            lobby.local_lane = 0;
            if (!changed) return;
        }
    }

    void host_lobby() {
        const auto capacity = lobby.rules.capacity;
        if (beacon && lobby.seats.size() < capacity)
            beacon->announce({options.address, options.port, options.rider.name, lobby.rules.course,
                              unsigned(lobby.seats.size()), capacity});
        if (peers.size() < max_race_players * 2)
            if (auto stream = listener->accept()) peers.emplace_back(std::move(*stream));
        bool changed = false;
        for (auto& peer : peers) {
            try {
                peer.link->flush();
                const auto packet = peer.link->receive();
                if (!packet) {
                    if (!peer.seat && Clock::now() - peer.last_message > 10s) peer.link.reset();
                    continue;
                }
                const auto message = decode_message(*packet);
                if (peer.seat) {
                    const auto ready = std::get_if<SetReady>(&message);
                    require(ready, "Expected ready status");
                    changed |= peer.seat->ready != ready->ready;
                    peer.seat->ready = ready->ready;
                    continue;
                }
                const auto join = std::get_if<JoinRace>(&message);
                require(join, "Expected rider selection");
                if (join->edition != lobby.rules.edition) {
                    peer.reject("Use the same game edition as the host");
                    continue;
                }
                unsigned occupied = 1;
                bool duplicate = options.rider.name == join->rider.name;
                for (const auto& other : peers) if (other.seat && other.link) {
                    ++occupied;
                    duplicate |= other.seat->rider.name == join->rider.name;
                }
                if (duplicate || occupied >= capacity) {
                    peer.reject(duplicate ? name_reserved : "Race is full");
                    continue;
                }
                validate(join->rider);
                peer.seat.emplace(join->rider, false);
                changed = true;
            } catch (const std::runtime_error&) {
                changed |= peer.seat.has_value();
                peer.reject("Invalid network race request or unavailable rider");
            }
        }
        if (changed) publish();
        else std::erase_if(peers, [](const Peer& peer) { return !peer.link; });
    }

    void guest_lobby() {
        auto message = receive_server(lobby.seats.empty() ? 15s : 10min);
        if (!message) return;
        if (std::holds_alternative<LoadRace>(*message)) {
            require(lobby.seats.size() >= 2 && std::ranges::all_of(lobby.seats, &LobbySeat::ready),
                    "Race started without ready players");
            loading = true;
            return;
        }
        auto state = std::get_if<LobbyState>(&*message);
        require(state && state->local_lane && state->seats.at(state->local_lane).rider == options.rider,
                "Invalid local network seat");
        require(state->rules.edition == game_edition(game), "Network race edition mismatch");
        if (!lobby.seats.empty()) require(state->rules == lobby.rules, "Race rules changed during setup");
        game.require(state->rules.course);
        for (const auto& seat : state->seats) validate(seat.rider);
        lobby = std::move(*state);
    }

    void broadcast(const RaceMessage& message) {
        const auto bytes = encode_message(message);
        for (auto& peer : peers) if (peer.link) {
            try {
                peer.link->send(bytes);
            } catch (const std::runtime_error&) {
                peer.link.reset();
            }
        }
    }

    void collect(Peer& peer, bool finishing) {
        if (!peer.link || peer.done) return;
        try {
            peer.link->flush();
            // Consume through the next needed tick, not arbitrary amounts of
            // queued data from one connection in a single render dispatch.
            while (finishing || peer.next <= tick) {
                const auto packet = peer.link->receive();
                if (!packet) {
                    require(Clock::now() - peer.last_message < 20s, "Rider timed out");
                    break;
                }
                peer.last_message = Clock::now();
                const auto message = decode_message(*packet);
                if (finishing && std::holds_alternative<RaceDone>(message)) {
                    const auto& result = std::get<RaceDone>(message);
                    require(result.tick == tick && result.checksum == checksum, "Rider result mismatch");
                    peer.done = true;
                    break;
                }
                const auto input = std::get_if<InputTick>(&message);
                require(input && input->tick == peer.next && peer.next < tick + window && peer.next < lobby.rules.ticks,
                        "Input outside the race window");
                peer.inputs[peer.next++ % window] = input->input;
            }
        } catch (const std::runtime_error&) {
            peer.reject("Rider input or result out of sync");
        }
    }

    std::optional<FieldTick> host_tick() {
        if (tick >= submitted) return {};
        FieldTick frame{tick};
        frame.inputs[0] = inputs[tick % window];
        unsigned lane = 0;
        bool waiting = false;
        for (auto& peer : peers) {
            ++lane;
            collect(peer, false);
            if (!peer.link) disconnected |= 1u << lane;
            else if (peer.next <= tick) waiting = true;
            else frame.inputs[lane] = peer.inputs[tick % window];
        }
        if (waiting) return {};
        frame.disconnected = disconnected;
        broadcast(frame);
        return frame;
    }

    std::optional<FieldTick> guest_tick() {
        if (expect_check) {
            auto message = receive_server(25s);
            if (!message) return {};
            const auto state = std::get_if<StateCheck>(&*message);
            if (!state || state->tick != tick || state->checksum != checksum)
                throw std::runtime_error("Network simulation diverged at tick " + std::to_string(tick));
            expect_check = false;
        }
        auto message = receive_server(25s);
        if (!message) return {};
        const auto frame = std::get_if<FieldTick>(&*message);
        require(frame && frame->tick == tick && tick < submitted &&
                !(frame->disconnected & (1u | (1u << lobby.local_lane))), "Network race lost its input sequence");
        const auto& sent = inputs[tick % window];
        const auto& received = frame->inputs[lobby.local_lane];
        require(sent == received, "Host changed local rider controls");
        return *frame;
    }
};

NetworkSession::NetworkSession(const Installation& game, const NetworkOptions& options)
    : data_(std::make_unique<Data>(game, options)) {}
NetworkSession::~NetworkSession() = default;
std::uint16_t NetworkSession::port() const { return data_->options.port; }
const LobbyState& NetworkSession::lobby() const { return data_->lobby; }

bool NetworkSession::poll_lobby() {
    auto& data = *data_;
    if (!data.loading) {
        if (data.server) data.guest_lobby();
        else data.host_lobby();
    }
    return data.loading;
}

void NetworkSession::ready(bool value) {
    auto& data = *data_;
    require(!data.loading && !data.lobby.seats.empty(), "No open lobby seat");
    if (data.server) data.server->send(encode_message(SetReady{value}));
    else {
        data.lobby.seats.front().ready = value;
        data.publish();
    }
}

bool NetworkSession::can_start() const {
    return data_->listener && lobby().seats.size() >= 2 && std::ranges::all_of(lobby().seats, &LobbySeat::ready);
}

void NetworkSession::start() {
    require(can_start(), "Wait for at least two riders and all ready signals");
    auto& data = *data_;
    data.beacon.reset();
    data.listener.reset();
    std::erase_if(data.peers, [](const Peer& peer) { return !peer.seat; });
    data.broadcast(LoadRace{});
    data.loading = true;
}

void NetworkSession::loaded(std::uint32_t checksum) {
    auto& data = *data_;
    data.tick = data.submitted = 0;
    data.started = data.expect_check = data.close_sent = false;
    data.progress = Clock::now();
    data.checksum = checksum;
    for (auto& peer : data.peers) {
        peer.next = 0;
        peer.loaded = peer.done = false;
    }
    if (data.server) data.server->send(encode_message(RaceLoaded{checksum}));
}

bool NetworkSession::racing() {
    auto& data = *data_;
    if (data.started) return true;
    if (data.server) {
        auto message = data.receive_server(120s);
        if (!message) return false;
        require(std::holds_alternative<RaceStart>(*message), "Expected synchronized countdown");
    } else {
        bool waiting = false;
        for (auto& peer : data.peers) if (peer.link && !peer.loaded) {
            try {
                peer.link->flush();
                if (auto packet = peer.link->receive()) {
                    const auto message = decode_message(*packet);
                    const auto load = std::get_if<RaceLoaded>(&message);
                    require(load && load->checksum == data.checksum, "Starting grid mismatch");
                    peer.loaded = true;
                } else {
                    require(Clock::now() - data.progress < 110s, "Rider load timeout");
                    waiting = true;
                }
            } catch (const std::runtime_error&) {
                peer.reject("Could not synchronize starting grid");
            }
        }
        if (waiting) return false;
        require(has_opponent(), "No connected rider finished loading this race");
        data.broadcast(RaceStart{});
        for (auto& peer : data.peers) peer.last_message = Clock::now();
    }
    data.started = true;
    return true;
}

bool NetworkSession::can_submit() const {
    return data_->started && data_->submitted < std::min(lobby().rules.ticks, data_->tick + window);
}
unsigned NetworkSession::next_input() const { return data_->submitted; }
void NetworkSession::submit(RiderInput input) {
    require(can_submit(), "Input queue is full");
    auto& data = *data_;
    if (data.server) data.server->send(encode_message(InputTick{data.submitted, input}));
    else require(input.keys.valid(), input.keys.mouse ? "Invalid mouse controls" : "Invalid joystick controls");
    data.inputs[data.submitted++ % window] = input;
}

std::optional<FieldTick> NetworkSession::advance() {
    auto& data = *data_;
    auto frame = data.server ? data.guest_tick() : data.host_tick();
    if (frame) ++data.tick;
    return frame;
}

void NetworkSession::check(std::uint32_t checksum) {
    auto& data = *data_;
    data.checksum = checksum;
    if (data.server) data.expect_check = true;
    else data.broadcast(StateCheck{data.tick, checksum});
}

void NetworkSession::finish(std::uint32_t checksum) {
    auto& data = *data_;
    data.checksum = checksum;
    if (data.server) data.server->send(encode_message(RaceDone{data.tick, checksum}));
}

bool NetworkSession::confirmed() {
    auto& data = *data_;
    if (data.server) {
        auto message = data.receive_server(25s);
        if (!message) return false;
        const auto result = std::get_if<RaceDone>(&*message);
        require(result && result->tick == data.tick && result->checksum == data.checksum, "Network result mismatch");
        return true;
    }
    if (!data.close_sent) {
        for (auto& peer : data.peers) data.collect(peer, true);
        for (const auto& peer : data.peers) if (peer.link && !peer.done) return false;
        data.broadcast(RaceDone{data.tick, data.checksum});
        data.close_sent = true;
        data.progress = Clock::now();
    }
    for (auto& peer : data.peers) if (peer.link) {
        try {
            if (peer.link->flush()) continue;
            if (Clock::now() - data.progress < 5s) return false;
            peer.link.reset();
        } catch (const std::runtime_error&) {
            peer.link.reset();
        }
    }
    return true;
}

bool NetworkSession::has_opponent() const {
    return data_->server || std::ranges::any_of(data_->peers, [](const Peer& peer) { return peer.link.has_value(); });
}
} // namespace boarder
