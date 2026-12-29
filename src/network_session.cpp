#include "network_session.hpp"
#include "roster_items.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
// Keep a small fixed window of commands in flight. No client sends poses,
// lap times or finish flags. Only the host assigns a tick to the whole field.
constexpr unsigned window = 8;
// Read past a full input window for controls, but bound work per connection.
constexpr unsigned receive_budget = window + 4;
constexpr auto heartbeat_interval = 2s;
constexpr auto name_reserved = "Player name already in use";

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// G 10092e40/10093130: the first directory match in each list wins.
// The native race carries full keys, so a later alias must not select a
// different config for the same character or board on another machine.
using Roster = std::map<std::string, std::string>;

Roster read_roster(const Installation& game, std::string_view list, std::string_view kind, std::string_view field) {
    Roster configs;
    for (const auto& entry : read_settings(game.require(list))) {
        if (entry.name != kind) continue;
        auto key = resource_key(text(entry.children, field));
        configs.try_emplace(roster_item_id(key), std::move(key));
    }
    return configs;
}

enum class SessionPhase { lobby, loading, waiting, racing, finishing, flushing, confirmed };

struct Peer {
    std::optional<RaceLink> link;
    std::optional<LobbySeat> seat;
    Clock::time_point last_message = Clock::now();
    std::array<RiderInput, window> inputs{};
    unsigned next = 0;
    bool loaded = false, done = false, pause_vote = false;

    explicit Peer(RaceLink stream) : link(std::move(stream)) {}

    void drop() {
        pause_vote = false;
        link.reset();
    }

    void reject(const char* reason) {
        try {
            link->send(encode_message(RaceError{reason}));
            link->flush();
        } catch (const std::runtime_error&) {
            // A closed connection cannot be notified of its rejection.
        }
        drop();
    }
};
} // namespace

struct NetworkSession::Data {
    const Installation& game;
    NetworkOptions options;
    const Roster characters = read_roster(game, "data/characters/player_types.txt", "player", "player_config_file");
    const Roster boards = read_roster(game, "data/boards/board_types.txt", "board", "board_config_file");
    LobbyState lobby;
    std::optional<RaceListener> listener;
    std::optional<RaceBeacon> beacon;
    std::vector<Peer> peers;
    std::optional<RaceLink> server;
    Clock::time_point progress = Clock::now();
    SessionPhase phase = SessionPhase::lobby;
    std::uint8_t disconnected = 0;
    unsigned round = 0, tick = 0, submitted = 0;
    std::array<RiderInput, window> inputs{};
    std::uint32_t checksum = 0;
    std::optional<StateCheck> expected_check;
    std::optional<FieldTick> pending_frame;
    bool local_pause_vote = false, shared_paused = false, pause_announced = false;
    Clock::time_point next_heartbeat{};

    Data(const Installation& installation, const NetworkOptions& settings) : game(installation), options(settings) {
        const auto edition = game_edition(game);
        const auto join = encode_message(JoinRace{edition, options.rider});
        validate(options.rider);
        if (options.host) {
            options.rules.edition = edition;
            lobby = {options.rules, {{options.rider, false}}, 0, options.live_room ? 1u : 0u};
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
        const auto character = roster_item_id(rider.player);
        require(std::ranges::contains(playable_riders, character), "Select a playable network rider");
        const auto player = characters.find(character);
        require(player != characters.end() && player->second == rider.player, "Character not in the network roster");
        const auto board = boards.find(roster_item_id(rider.board));
        require(board != boards.end() && board->second == rider.board, "Board not in the network roster");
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

    void reset_readiness() {
        lobby.seats.front().ready = false;
        for (auto& peer : peers)
            if (peer.seat) peer.seat->ready = false;
    }
    void publish() {
        // Compact only in the lobby. Race reports retain their starting lanes;
        // the seat carries its score even when its lobby lane changes.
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
        // An earlier connection may still be assembling its Join. Process
        // departures first, regardless of connection order, before reserving names.
        bool changed = false;
        for (auto& peer : peers) if (peer.seat) {
            try {
                peer.link->flush();
                // Guests wait for a Ready echo. Look past a final toggle for
                // EOF, without letting a busy stream monopolize the lobby.
                for (unsigned attempt = 0; attempt < 2; ++attempt) {
                    const auto packet = peer.link->receive();
                    if (!packet) break;
                    const auto message = decode_message(*packet);
                    const auto ready = std::get_if<SetReady>(&message);
                    require(ready && bool(ready->revision) == options.live_room &&
                            ready->revision <= lobby.revision, "Expected ready status");
                    // Course changes and round completion can overtake Ready.
                    if (ready->revision != lobby.revision) continue;
                    changed |= peer.seat->ready != ready->ready;
                    peer.seat->ready = ready->ready;
                }
            } catch (const std::runtime_error&) {
                peer.reject("Expected ready status");
                changed = true;
            }
        }
        for (auto& peer : peers) if (!peer.seat) {
            try {
                const auto packet = peer.link->receive();
                if (!packet) {
                    if (Clock::now() - peer.last_message > 10s) peer.link.reset();
                    continue;
                }
                const auto message = decode_message(*packet);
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
            phase = SessionPhase::loading;
            return;
        }
        auto state = std::get_if<LobbyState>(&*message);
        require(state && state->local_lane && state->seats.at(state->local_lane).rider == options.rider,
                "Invalid local network seat");
        require(state->rules.edition == game_edition(game), "Network race edition mismatch");
        require(bool(state->revision) == options.live_room,
                options.live_room ? "Host is running a scheduled race; join it from the launcher or command line"
                                  : "Host has a live network room; join it from the original game menu");
        if (options.live_room) {
            if (state->revision < lobby.revision) return;
            if (lobby.revision) {
                const auto& old = lobby.rules;
                const auto& next = state->rules;
                require(state->completed_rounds == lobby.completed_rounds && next.capacity == old.capacity &&
                        next.ticks == old.ticks && next.rounds == old.rounds &&
                        (state->revision != lobby.revision || next == old), "Unexpected live room update");
            }
            round = state->completed_rounds;
        } else if (!lobby.seats.empty()) {
            require(state->rules == lobby.rules, "Race rules changed during setup");
        }
        game.require(state->rules.course);
        for (const auto& seat : state->seats) validate(seat.rider);
        lobby = std::move(*state);
    }

    void broadcast(const RaceMessage& message) {
        const auto bytes = encode_message(message);
        for (auto& peer : peers) if (peer.link) {
            try {
                peer.link->send(bytes);
                peer.link->flush();
            } catch (const std::runtime_error&) {
                peer.drop();
            }
        }
    }

    void send_server(const RaceMessage& message) {
        server->send(encode_message(message));
        server->flush();
    }

    void clear_pause() {
        local_pause_vote = shared_paused = pause_announced = false;
        next_heartbeat = {};
        for (auto& peer : peers) peer.pause_vote = false;
    }

    bool has_guest() const {
        return std::ranges::any_of(peers, [](const Peer& peer) { return peer.link.has_value(); });
    }

    bool collect(Peer& peer) {
        if (!peer.link) return true;
        const bool finishing = phase == SessionPhase::finishing;
        try {
            peer.link->flush();
            for (unsigned attempt = 0; attempt < receive_budget; ++attempt) {
                const auto packet = peer.link->receive();
                if (!packet) {
                    require(peer.done || Clock::now() - peer.last_message < 20s, "Rider timed out");
                    return true;
                }
                require(!peer.done, "Unexpected traffic after rider result");
                const auto message = decode_message(*packet);
                peer.last_message = Clock::now();
                if (const auto vote = std::get_if<PauseVote>(&message)) {
                    require(vote->round == round, "Pause vote outside the current round");
                    // Votes sent before the guest learns that the field has ended
                    // can precede its result on this connection.
                    if (!finishing) peer.pause_vote = vote->paused;
                    continue;
                }
                if (const auto heartbeat = std::get_if<PauseHeartbeat>(&message)) {
                    // The guest can send while still seeing a hold we already
                    // lifted. Its stream has no acknowledgement of that lift.
                    require(heartbeat->round == round && pause_announced, "Unexpected rider pause heartbeat");
                    continue;
                }
                if (const auto result = std::get_if<RaceDone>(&message); finishing && result) {
                    require(result->tick == tick && result->checksum == checksum, "Rider result mismatch");
                    peer.done = true;
                    // A Done queued ahead of EOF does not leave a peer to acknowledge.
                    continue;
                }
                const auto input = std::get_if<InputTick>(&message);
                require(input && input->tick == peer.next && peer.next < tick + window && peer.next < lobby.rules.ticks,
                        "Input outside the race window");
                peer.inputs[peer.next++ % window] = input->input;
            }
            return false;
        } catch (const std::runtime_error&) {
            peer.reject("Rider input or result out of sync");
            return true;
        }
    }

    bool update_host_pause() {
        bool changed = false;
        for (;;) {
            require(has_guest(), "Last network rider disconnected during the race");
            const bool voted = local_pause_vote || std::ranges::any_of(peers, &Peer::pause_vote);
            const bool hold = voted && tick < lobby.rules.ticks;
            if (hold == shared_paused) return changed;
            shared_paused = hold;
            if (hold) {
                pause_announced = true;
                next_heartbeat = Clock::now() + heartbeat_interval;
            }
            // A failed send can drop a voter; recalculate before committing.
            broadcast(PauseState{round, tick, hold});
            changed = true;
        }
    }

    bool poll_host_race() {
        bool drained = true;
        for (auto& peer : peers) drained &= collect(peer);
        bool changed = update_host_pause();
        if (shared_paused && Clock::now() >= next_heartbeat) {
            next_heartbeat = Clock::now() + heartbeat_interval;
            broadcast(PauseHeartbeat{round});
            changed |= update_host_pause();
        }
        return drained && !changed && !shared_paused;
    }

    std::optional<FieldTick> host_tick() {
        if (!poll_host_race() || tick >= submitted) return {};
        FieldTick frame{tick};
        frame.inputs[0] = inputs[tick % window];
        unsigned lane = 0;
        for (const auto& peer : peers) {
            ++lane;
            if (!peer.link) disconnected |= 1u << lane;
            else if (peer.next <= tick) return {};
            else frame.inputs[lane] = peer.inputs[tick % window];
        }
        frame.disconnected = disconnected;
        broadcast(frame);
        return frame;
    }

    bool guest_control(const RaceMessage& message) {
        if (expected_check) {
            const auto state = std::get_if<StateCheck>(&message);
            if (!state || state->tick != expected_check->tick || state->checksum != expected_check->checksum)
                throw std::runtime_error("Network simulation diverged at tick " + std::to_string(expected_check->tick));
            expected_check.reset();
            return true;
        }
        if (const auto state = std::get_if<PauseState>(&message)) {
            require(state->round == round && state->tick == tick && state->paused != shared_paused,
                    "Network pause transition out of sequence");
            shared_paused = state->paused;
            if (shared_paused) next_heartbeat = Clock::now() + heartbeat_interval;
            return true;
        }
        if (const auto heartbeat = std::get_if<PauseHeartbeat>(&message)) {
            // Host transitions and heartbeats share a FIFO stream. While
            // finishing, shared_paused still tracks that stream, not the UI.
            require(heartbeat->round == round && shared_paused, "Unexpected host pause heartbeat");
            return true;
        }
        return false;
    }

    std::optional<FieldTick> poll_guest_race() {
        for (unsigned attempt = 0; attempt < receive_budget; ++attempt) {
            const auto message = receive_server(25s);
            if (!message) break;
            const bool was_paused = shared_paused;
            if (guest_control(*message)) {
                if (shared_paused != was_paused) break;
                continue;
            }

            const auto frame = std::get_if<FieldTick>(&*message);
            require(frame && !shared_paused && frame->tick == tick && tick < submitted &&
                    !(frame->disconnected & (1u | (1u << lobby.local_lane))), "Network race lost its input sequence");
            require(inputs[tick % window] == frame->inputs[lobby.local_lane], "Host changed local rider controls");
            return *frame;
        }
        if (shared_paused && Clock::now() >= next_heartbeat) {
            next_heartbeat = Clock::now() + heartbeat_interval;
            send_server(PauseHeartbeat{round});
        }
        return {};
    }

    void poll_without_tick() {
        if (!server) {
            poll_host_race();
        } else if (!pending_frame) {
            // A check or pause beyond this frame cannot be interpreted
            // until the simulation consumes it.
            pending_frame = poll_guest_race();
        } else {
            server->flush();
            require(Clock::now() - progress < 25s, "Network race host timed out");
        }
    }

    std::optional<FieldTick> guest_tick() {
        if (pending_frame) return std::exchange(pending_frame, std::nullopt);
        return poll_guest_race();
    }
};

NetworkSession::NetworkSession(const Installation& game, const NetworkOptions& options)
    : data_(std::make_unique<Data>(game, options)) {}
NetworkSession::~NetworkSession() = default;
std::uint16_t NetworkSession::port() const { return data_->options.port; }
const LobbyState& NetworkSession::lobby() const { return data_->lobby; }

bool NetworkSession::poll_lobby() {
    auto& data = *data_;
    if (data.phase == SessionPhase::lobby) {
        if (data.server) data.guest_lobby();
        else data.host_lobby();
    }
    return data.phase != SessionPhase::lobby;
}

void NetworkSession::ready(bool value) {
    auto& data = *data_;
    require(data.phase == SessionPhase::lobby && !data.lobby.seats.empty(), "No open lobby seat");
    if (data.server) data.server->send(encode_message(SetReady{value, data.lobby.revision}));
    else {
        data.lobby.seats.front().ready = value;
        data.publish();
    }
}

bool NetworkSession::can_start() const {
    return data_->phase == SessionPhase::lobby && data_->listener && lobby().seats.size() >= 2 &&
           std::ranges::all_of(lobby().seats, &LobbySeat::ready);
}

void NetworkSession::start() {
    require(can_start(), "Wait for at least two riders and all ready signals");
    auto& data = *data_;
    const auto ready_count = data.lobby.seats.size();
    // Apply pending lobby changes before committing the starting roster.
    // Do not start a smaller field than the caller requested.
    data.host_lobby();
    if (data.lobby.seats.size() != ready_count || !can_start()) return;
    if (!data.options.live_room) {
        data.beacon.reset();
        data.listener.reset();
    } // A live room keeps its port but only accepts and advertises in host_lobby.
    std::erase_if(data.peers, [](const Peer& peer) { return !peer.seat; });
    data.broadcast(LoadRace{});
    data.phase = SessionPhase::loading;
}
void NetworkSession::select_course(std::string course, std::string weather) {
    auto& data = *data_;
    require(data.options.live_room && data.listener && data.phase == SessionPhase::lobby,
            "Only the live room host can change the course in the lobby");
    auto& rules = data.lobby.rules;
    if (rules.course == course && rules.weather == weather) return;
    require(valid_race_course(course), "Unsupported race course");
    require(valid_race_weather(weather), "Unsupported race weather");
    data.game.require(course);
    rules.course = std::move(course);
    rules.weather = std::move(weather);
    ++data.lobby.revision;
    data.reset_readiness();
    data.publish();
}
void NetworkSession::return_to_lobby(const std::array<unsigned, max_race_players>& totals) {
    auto& data = *data_;
    require(data.options.live_room && data.phase == SessionPhase::confirmed, "No confirmed live round");
    auto& lobby = data.lobby;
    ++lobby.revision;
    data.round = ++lobby.completed_rounds;
    data.disconnected = 0;
    data.progress = Clock::now();
    data.phase = SessionPhase::lobby;
    if (data.server) {
        // Keep the expected revision but withhold Ready until an authoritative
        // roster arrives. The next snapshot may also change the local lane.
        lobby.seats.clear();
        return;
    }
    lobby.seats.front().points = totals[0];
    for (std::size_t i = 0; i < data.peers.size(); ++i)
        data.peers[i].seat->points = totals[i + 1];
    data.reset_readiness();
    data.publish();
}
void NetworkSession::loaded(std::uint32_t checksum) {
    auto& data = *data_;
    require(data.phase == SessionPhase::loading ||
            (data.phase == SessionPhase::confirmed && !data.options.live_room), "No new starting grid to load");
    if (data.phase == SessionPhase::confirmed) ++data.round;
    data.tick = data.submitted = 0;
    data.expected_check.reset();
    data.pending_frame.reset();
    data.clear_pause();
    data.progress = Clock::now();
    data.checksum = checksum;
    for (auto& peer : data.peers) {
        peer.next = 0;
        peer.loaded = peer.done = false;
    }
    if (data.server) data.server->send(encode_message(RaceLoaded{checksum}));
    data.phase = SessionPhase::waiting;
}

bool NetworkSession::racing() {
    auto& data = *data_;
    // The host is a participant too. Do not consume anyone else's load
    // acknowledgement until the local grid (including its checksum) exists.
    if (data.phase == SessionPhase::racing) {
        data.poll_without_tick();
        return true;
    }
    if (data.phase != SessionPhase::waiting) return false;
    if (data.server) {
        auto message = data.receive_server(120s);
        if (!message) return false;
        require(std::holds_alternative<RaceStart>(*message), "Expected synchronized countdown");
    } else {
        bool waiting = false;
        for (auto& peer : data.peers) if (peer.link) {
            try {
                if (!peer.loaded) {
                    if (auto packet = peer.link->receive()) {
                        const auto message = decode_message(*packet);
                        // Ready may cross Load in flight. The roster is frozen;
                        // only a matching Loaded can release this rider.
                        if (auto load = std::get_if<RaceLoaded>(&message)) {
                            require(load->checksum == data.checksum, "Starting grid mismatch");
                            peer.loaded = true;
                        } else {
                            const auto ready = std::get_if<SetReady>(&message);
                            require(ready && bool(ready->revision) == data.options.live_room &&
                                    ready->revision <= data.lobby.revision, "Expected starting grid");
                        }
                    }
                }
                if (peer.loaded) {
                    // Keep observing EOF while the other riders are loading.
                    // No input is legal until the host sends Start.
                    require(!peer.link->receive(), "Unexpected packet before countdown");
                } else {
                    require(Clock::now() - data.progress < 110s, "Rider load timeout");
                    waiting = true;
                }
            } catch (const std::runtime_error&) {
                peer.reject("Could not synchronize starting grid");
            }
        }
        if (waiting) return false;
        data.broadcast(RaceStart{});
        require(has_opponent(), "No connected rider finished loading this race");
        for (auto& peer : data.peers) peer.last_message = Clock::now();
    }
    data.phase = SessionPhase::racing;
    return true;
}

void NetworkSession::request_pause(bool value) {
    auto& data = *data_;
    if (data.phase != SessionPhase::racing || data.tick >= data.lobby.rules.ticks || data.local_pause_vote == value)
        return;
    data.local_pause_vote = value;
    if (data.server) data.send_server(PauseVote{data.round, value});
}

bool NetworkSession::paused() const {
    return data_->phase == SessionPhase::racing && data_->shared_paused;
}

bool NetworkSession::can_submit() const {
    return data_->phase == SessionPhase::racing && !data_->shared_paused &&
           data_->submitted < std::min(lobby().rules.ticks, data_->tick + window);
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
    if (data.phase != SessionPhase::racing) return {};
    auto frame = data.server ? data.guest_tick() : data.host_tick();
    if (frame) ++data.tick;
    return frame;
}

void NetworkSession::check(std::uint32_t checksum) {
    auto& data = *data_;
    require(data.phase == SessionPhase::racing && !data.shared_paused, "No active race to check");
    const StateCheck state{data.tick, checksum};
    if (data.server) data.expected_check = state;
    else data.broadcast(state);
}

void NetworkSession::finish(std::uint32_t checksum) {
    auto& data = *data_;
    require(data.phase == SessionPhase::racing, "No active race to finish");
    data.checksum = checksum;
    if (data.server) data.send_server(RaceDone{data.tick, checksum});
    data.phase = SessionPhase::finishing;
}

bool NetworkSession::confirmed() {
    auto& data = *data_;
    if (data.phase != SessionPhase::finishing && data.phase != SessionPhase::flushing)
        return data.phase == SessionPhase::confirmed;
    if (data.server) {
        require(!data.pending_frame, "Network result mismatch");
        for (unsigned attempt = 0; attempt < receive_budget; ++attempt) {
            const auto message = data.receive_server(25s);
            if (!message) return false;
            if (data.guest_control(*message)) continue;
            const auto result = std::get_if<RaceDone>(&*message);
            require(result && result->tick == data.tick && result->checksum == data.checksum, "Network result mismatch");
            data.clear_pause();
            data.phase = SessionPhase::confirmed;
            return true;
        }
        return false;
    }
    if (data.phase == SessionPhase::finishing) {
        bool drained = true;
        for (auto& peer : data.peers) drained &= data.collect(peer);
        require(data.has_guest(), "Last network rider disconnected during result confirmation");
        if (!drained || std::ranges::any_of(data.peers, [](const Peer& peer) { return peer.link && !peer.done; }))
            return false;
        data.broadcast(RaceDone{data.tick, data.checksum});
        data.phase = SessionPhase::flushing;
        data.progress = Clock::now();
    }
    bool flushed = true;
    for (auto& peer : data.peers) if (peer.link) {
        try {
            if (peer.link->flush()) continue;
            if (Clock::now() - data.progress < 5s) flushed = false;
            else peer.drop();
        } catch (const std::runtime_error&) {
            peer.drop();
        }
    }
    require(data.has_guest(), "Last network rider disconnected during result confirmation");
    if (!flushed) return false;
    data.clear_pause();
    data.phase = SessionPhase::confirmed;
    return true;
}

bool NetworkSession::has_opponent() const {
    return data_->server || data_->has_guest();
}
} // namespace boarder
