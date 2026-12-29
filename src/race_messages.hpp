#pragma once
#include "race_link.hpp"
#include "movement.hpp"
#include <array>
#include <variant>

namespace boarder {
struct Racer {
    std::string name, player, board; // UTF-8 display name and normalized installed config keys
    bool goofy = false;
    bool operator==(const Racer&) const = default;
};
struct RaceRules {
    std::string edition, course, weather;
    unsigned capacity = 2, rounds = 1, ticks = 60000;
    bool operator==(const RaceRules&) const = default;
};
struct LobbySeat {
    Racer rider;
    bool ready = false;
    unsigned points = 0;
    bool operator==(const LobbySeat&) const = default;
};
struct JoinRace { std::string edition; Racer rider; };
struct LobbyState {
    RaceRules rules;
    std::vector<LobbySeat> seats;
    unsigned local_lane;
    unsigned revision = 0; // Zero for scheduled races; live rooms start at one.
    unsigned completed_rounds = 0;
};
struct SetReady { bool ready; unsigned revision = 0; };
struct LoadRace {};
struct RaceLoaded { std::uint32_t checksum; };
struct RaceStart {};
struct RiderInput {
    RideActions keys{};
    bool recover = false;
    bool operator==(const RiderInput&) const = default;
};
struct InputTick { unsigned tick; RiderInput input; };
struct FieldTick {
    unsigned tick;
    std::uint8_t disconnected = 0;
    std::array<RiderInput, max_race_players> inputs{};
};
struct StateCheck { unsigned tick; std::uint32_t checksum; };
struct RaceDone { unsigned tick; std::uint32_t checksum; };
struct RaceError { std::string reason; };
struct PauseVote { unsigned round; bool paused; };
struct PauseState { unsigned round; unsigned tick; bool paused; }; // tick is the next uncommitted field tick.
struct PauseHeartbeat { unsigned round; };
using RaceMessage = std::variant<JoinRace, LobbyState, SetReady, LoadRace, RaceLoaded, RaceStart,
                                 InputTick, FieldTick, StateCheck, RaceDone, RaceError,
                                 PauseVote, PauseState, PauseHeartbeat>;

bool valid_race_name(std::string_view name);
bool valid_race_course(std::string_view course);
bool valid_race_weather(std::string_view weather);
std::string encode_message(const RaceMessage& message);
RaceMessage decode_message(std::string_view bytes);
} // namespace boarder
