#include "race_messages.hpp"
#include "legacy_text.hpp"
#include <algorithm>
#include <stdexcept>

namespace boarder {
bool valid_race_name(std::string_view name) {
    constexpr unsigned name_limit = 19;
    if (name.size() > 2 * name_limit || name.find_first_of("\"<>&|/\\:;,[]{}") != name.npos) return false;
    unsigned length = 0;
    bool visible = false;
    try {
        while (!name.empty()) {
            const auto code = take_latin1_byte(name);
            if (++length > name_limit || code < 32 || (code >= 127 && code < 160) || code == 0xad) return false;
            if (code != ' ' && code != 0xa0) visible = true;
        }
    } catch (const std::runtime_error&) {
        return false; // Malformed UTF-8 or outside the game's Latin-1 character set.
    }
    return visible;
}

bool valid_race_course(std::string_view course) {
    constexpr std::string_view regions[] = {"data/levels/alpine", "data/levels/forest", "data/levels/village"};
    constexpr std::string_view tracks[] = {"/tracks/easy/resource_config.txt", "/tracks/medium/resource_config.txt",
                                           "/tracks/hard/resource_config.txt"};
    const auto split = course.find("/tracks/");
    return split != course.npos && std::ranges::contains(regions, course.substr(0, split)) &&
           std::ranges::contains(tracks, course.substr(split));
}

bool valid_race_weather(std::string_view weather) {
    constexpr std::string_view choices[] = {"day", "night", "cloudy", "sunset"};
    return std::ranges::contains(choices, weather);
}

namespace {
// IDs are independent of the order of alternatives in RaceMessage.
enum class Kind : std::uint8_t {
    Join = 1, Lobby = 2, Ready = 3, Load = 4, Loaded = 5, Start = 6,
    Input = 7, Field = 8, Check = 9, Done = 10, Error = 11,
    PauseVote = 12, PauseState = 13, PauseHeartbeat = 14, LiveLobby = 15, LiveReady = 16
};
enum class Device : std::uint8_t { Keyboard = 0, Stick = 1, Mouse = 2 };
static_assert(race_protocol <= 255 && max_race_players == 8);
constexpr unsigned scheduled_round_limit = 20, tick_limit = 120000;

void require(bool valid, const char* reason) {
    if (!valid) throw std::runtime_error(reason);
}

void check_edition(std::string_view edition) {
    require(edition == "Boarder Zone" || edition == "Supreme Snowboarding", "Unsupported race edition");
}

bool config_key(std::string_view key, std::string_view prefix, std::string_view suffix) {
    if (key.size() > 255 || !key.starts_with(prefix)) return false;
    key.remove_prefix(prefix.size());
    if (!key.ends_with(suffix)) return false;
    key.remove_suffix(suffix.size());
    return !key.empty() && key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") == key.npos;
}

void check_rider(const Racer& rider) {
    require(valid_race_name(rider.name), "Invalid race name");
    require(config_key(rider.player, "data/characters/", "/plrcnf.txt"), "Invalid race character");
    require(config_key(rider.board, "data/boards/", "/boardcnf.txt"), "Invalid race board");
}

void check_lobby(const LobbyState& lobby, std::size_t count) {
    const auto& rules = lobby.rules;
    check_edition(rules.edition);
    require(valid_race_course(rules.course), "Unsupported race course");
    require(valid_race_weather(rules.weather), "Unsupported race weather");
    require(rules.capacity >= 2 && rules.capacity <= max_race_players, "Invalid race capacity");
    require(rules.rounds >= 1 && rules.rounds <= (lobby.revision ? 1 : scheduled_round_limit),
            "Invalid race rounds");
    require(rules.ticks >= 1 && rules.ticks <= tick_limit, "Invalid race duration");
    require(count <= rules.capacity && lobby.local_lane < count, "Invalid race seats");
    require(lobby.completed_rounds == 0 || lobby.completed_rounds < lobby.revision, "Invalid completed race count");
}

void check_seats(const LobbyState& lobby) {
    const auto& seats = lobby.seats;
    for (std::size_t i = 0; i < seats.size(); ++i) {
        require(lobby.completed_rounds != 0 || seats[i].points == 0, "Race points require completed rounds");
        for (std::size_t j = 0; j < i; ++j)
            require(seats[i].rider.name != seats[j].rider.name, "Duplicate race name");
    }
}

unsigned checked_revision(unsigned revision) {
    require(revision != 0, "Invalid live lobby revision");
    return revision;
}

unsigned checked_tick(unsigned tick) {
    require(tick <= tick_limit, "Invalid race tick");
    return tick;
}

void check_reason(std::string_view reason) {
    require(reason.size() <= 255 && reason.find_first_not_of(' ') != reason.npos, "Invalid race error length");
    for (unsigned char code : reason)
        require(code >= 32 && code < 127, "Invalid race error");
}

void check_controls(const RideActions& keys) {
    require(keys.valid(), keys.mouse ? "Invalid mouse controls" : "Invalid joystick controls");
}

struct Writer {
    std::string& bytes;
    void byte(unsigned value) { bytes += static_cast<char>(value); }
    void word(std::uint32_t value) {
        byte(value >> 24);
        byte(value >> 16);
        byte(value >> 8);
        byte(value);
    }
    void text(std::string_view value) {
        require(value.size() <= 255, "Race string too long");
        byte(static_cast<unsigned>(value.size()));
        bytes += value;
    }
    void header(Kind kind) {
        byte(race_protocol);
        byte(static_cast<unsigned>(kind));
    }
    void rider(const Racer& value) {
        check_rider(value);
        text(value.name);
        text(value.player);
        text(value.board);
        byte(value.goofy);
    }
    void axis(std::uint16_t bits) {
        byte(bits >> 8);
        byte(bits);
    }
    void input(const RiderInput& value) {
        const auto& keys = value.keys;
        check_controls(keys);
        const auto device = keys.stick ? Device::Stick : keys.mouse ? Device::Mouse : Device::Keyboard;
        byte(static_cast<unsigned>(device));
        byte(keys.left | keys.right << 1 | keys.forward << 2 | keys.backward << 3 |
             keys.cant << 4 | keys.trick << 5 | keys.jump << 6 | value.recover << 7);
        if (keys.stick) {
            axis(static_cast<std::uint16_t>(keys.stick->x));
            axis(static_cast<std::uint16_t>(keys.stick->y));
        } else if (keys.mouse) {
            axis(keys.mouse->x);
            axis(keys.mouse->y);
        }
    }
    void operator()(const JoinRace& join) {
        header(Kind::Join);
        check_edition(join.edition);
        text(join.edition);
        rider(join.rider);
    }
    void operator()(const LobbyState& lobby) {
        const bool live = lobby.revision != 0;
        header(live ? Kind::LiveLobby : Kind::Lobby);
        const auto& rules = lobby.rules;
        check_lobby(lobby, lobby.seats.size());
        check_seats(lobby);
        text(rules.edition);
        text(rules.course);
        text(rules.weather);
        byte(rules.capacity);
        byte(rules.rounds);
        word(rules.ticks);
        byte(static_cast<unsigned>(lobby.seats.size()));
        byte(lobby.local_lane);
        if (live) {
            word(lobby.revision);
            word(lobby.completed_rounds);
        }
        for (const auto& seat : lobby.seats) {
            rider(seat.rider);
            byte(seat.ready);
            if (live) word(seat.points);
        }
    }
    void operator()(SetReady ready) {
        header(ready.revision ? Kind::LiveReady : Kind::Ready);
        byte(ready.ready);
        if (ready.revision) word(ready.revision);
    }
    void operator()(LoadRace) { header(Kind::Load); }
    void operator()(RaceLoaded loaded) { header(Kind::Loaded); word(loaded.checksum); }
    void operator()(RaceStart) { header(Kind::Start); }
    void operator()(const InputTick& sample) {
        header(Kind::Input);
        word(checked_tick(sample.tick));
        input(sample.input);
    }
    void operator()(const FieldTick& field) {
        bytes.reserve(7 + max_race_players * 6); // Header, tick, disconnect mask, up to eight analog inputs.
        header(Kind::Field);
        word(checked_tick(field.tick));
        byte(field.disconnected);
        for (const auto& sample : field.inputs) input(sample);
    }
    void operator()(StateCheck check) { header(Kind::Check); word(checked_tick(check.tick)); word(check.checksum); }
    void operator()(RaceDone done) { header(Kind::Done); word(checked_tick(done.tick)); word(done.checksum); }
    void operator()(const RaceError& error) {
        header(Kind::Error);
        check_reason(error.reason);
        text(error.reason);
    }
    void operator()(PauseVote vote) {
        header(Kind::PauseVote);
        word(vote.round);
        byte(vote.paused);
    }
    void operator()(PauseState state) {
        header(Kind::PauseState);
        word(state.round);
        word(checked_tick(state.tick));
        byte(state.paused);
    }
    void operator()(PauseHeartbeat heartbeat) {
        header(Kind::PauseHeartbeat);
        word(heartbeat.round);
    }
};

struct Reader {
    std::string_view bytes;
    std::uint8_t byte() {
        require(!bytes.empty(), "Incomplete race message");
        const auto value = static_cast<std::uint8_t>(bytes.front());
        bytes.remove_prefix(1);
        return value;
    }
    std::uint32_t word() {
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) value = (value << 8) | byte();
        return value;
    }
    std::string text() {
        const auto length = byte();
        require(length <= bytes.size(), "Incomplete race string");
        const auto value = bytes.substr(0, length);
        bytes.remove_prefix(length);
        return std::string(value);
    }
    bool flag() {
        const auto value = byte();
        require(value <= 1, "Invalid race flag");
        return value != 0;
    }
    Racer rider() {
        Racer value{text(), text(), text(), flag()};
        check_rider(value);
        return value;
    }
    std::uint16_t axis() {
        const auto high = byte();
        return static_cast<std::uint16_t>((high << 8) | byte());
    }
    RiderInput input() {
        const auto device = static_cast<Device>(byte());
        const auto bits = byte();
        RiderInput value{{bool(bits & 1), bool(bits & 2), bool(bits & 4), bool(bits & 8),
                          bool(bits & 16), bool(bits & 32), bool(bits & 64)}, bool(bits & 128)};
        switch (device) {
        case Device::Keyboard: break;
        case Device::Stick:
            value.keys.stick = StickAxes{static_cast<std::int16_t>(axis()), static_cast<std::int16_t>(axis())};
            break;
        case Device::Mouse:
            value.keys.mouse = MouseAxes{axis(), axis()};
            break;
        default: throw std::runtime_error("Unsupported race input device");
        }
        check_controls(value.keys);
        return value;
    }
    RaceMessage message() {
        require(byte() == race_protocol, "Unsupported race protocol");
        const auto kind = static_cast<Kind>(byte());
        switch (kind) {
        case Kind::Join: {
            JoinRace join{text(), rider()};
            check_edition(join.edition);
            return join;
        }
        case Kind::Lobby:
        case Kind::LiveLobby: {
            LobbyState lobby{{text(), text(), text(), byte(), byte(), word()}, {}, 0};
            const auto count = byte();
            lobby.local_lane = byte();
            const bool live = kind == Kind::LiveLobby;
            if (live) {
                lobby.revision = checked_revision(word());
                lobby.completed_rounds = word();
            }
            check_lobby(lobby, count);
            lobby.seats.reserve(count);
            for (unsigned i = 0; i < count; ++i) lobby.seats.push_back({rider(), flag(), live ? word() : 0});
            check_seats(lobby);
            return lobby;
        }
        case Kind::Ready: return SetReady{flag()};
        case Kind::LiveReady: return SetReady{flag(), checked_revision(word())};
        case Kind::Load: return LoadRace{};
        case Kind::Loaded: return RaceLoaded{word()};
        case Kind::Start: return RaceStart{};
        case Kind::Input: return InputTick{checked_tick(word()), input()};
        case Kind::Field: {
            FieldTick field{checked_tick(word()), byte()};
            for (auto& sample : field.inputs) sample = input();
            return field;
        }
        case Kind::Check: return StateCheck{checked_tick(word()), word()};
        case Kind::Done: return RaceDone{checked_tick(word()), word()};
        case Kind::Error: {
            RaceError error{text()};
            check_reason(error.reason);
            return error;
        }
        case Kind::PauseVote: return PauseVote{word(), flag()};
        case Kind::PauseState: return PauseState{word(), checked_tick(word()), flag()};
        case Kind::PauseHeartbeat: return PauseHeartbeat{word()};
        }
        throw std::runtime_error("Unknown race message");
    }
};
} // namespace

std::string encode_message(const RaceMessage& message) {
    std::string bytes;
    std::visit(Writer{bytes}, message);
    require(bytes.size() <= race_message_limit, "Oversized race message");
    return bytes;
}

RaceMessage decode_message(std::string_view bytes) {
    require(bytes.size() <= race_message_limit, "Oversized race message");
    Reader reader{bytes};
    auto message = reader.message();
    require(reader.bytes.empty(), "Trailing race message data");
    return message;
}
} // namespace boarder
