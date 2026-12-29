#include "race_messages.hpp"
#include <initializer_list>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool valid, const char* reason) {
    if (!valid) throw std::logic_error(reason);
}
void reject(auto action) {
    try { action(); } catch (const std::runtime_error&) { return; }
    throw std::logic_error("Accepted an invalid race message");
}

// Build a raw payload without relying on encode_message to accept or normalize it.
std::string raw(unsigned kind, std::initializer_list<unsigned> payload = {}) {
    std::string bytes{static_cast<char>(race_protocol), static_cast<char>(kind)};
    for (auto value : payload) bytes += static_cast<char>(value);
    return bytes;
}
std::string sized(std::string_view text) {
    return static_cast<char>(text.size()) + std::string(text);
}
std::string seat_bytes(const LobbySeat& seat) {
    const auto& racer = seat.rider;
    return sized(racer.name) + sized(racer.player) + sized(racer.board) +
           static_cast<char>(racer.goofy) + static_cast<char>(seat.ready);
}

const Racer rider{"Zoë", "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt"};
const RaceRules rules{"Boarder Zone", "data/levels/village/tracks/easy/resource_config.txt", "night", 2, 20, 120000};

void control_messages() {
    const auto join = raw(1) + sized(rules.edition) + sized(rider.name) + sized(rider.player) + sized(rider.board) + '\0';
    auto other_foot = join;
    other_foot.back() = 1;
    check(std::get<JoinRace>(decode_message(other_foot)).rider.goofy, "Lost the rider's starting stance");
    other_foot.back() = 2;
    reject([&] { decode_message(other_foot); });
    check(encode_message(JoinRace{rules.edition, rider}) == join, "Incorrect UTF-8 join lengths or field order");
    const auto joined = std::get<JoinRace>(decode_message(join));
    check(joined.edition == rules.edition && joined.rider == rider, "Lost join settings");
    const auto ready = std::get<SetReady>(decode_message(raw(3, {0})));
    check(encode_message(SetReady{true}) == raw(3, {1}) && !ready.ready && ready.revision == 0,
          "Wrong scheduled ready flag or revision");
    check(encode_message(LoadRace{}) == raw(4) && std::holds_alternative<LoadRace>(decode_message(raw(4))),
          "Incorrect load command");
    const auto loaded = raw(5, {0x80, 0, 0xff, 1});
    check(encode_message(RaceLoaded{0x8000ff01}) == loaded &&
          std::get<RaceLoaded>(decode_message(loaded)).checksum == 0x8000ff01, "Lost load checksum bits");
    check(encode_message(RaceStart{}) == raw(6) && std::holds_alternative<RaceStart>(decode_message(raw(6))),
          "Incorrect start command");
    const auto check_bytes = raw(9, {0, 1, 0xd4, 0xc0, 0xab, 0xcd, 0x12, 0x34});
    const auto state = std::get<StateCheck>(decode_message(check_bytes));
    check(state.tick == 120000 && state.checksum == 0xabcd1234 && encode_message(state) == check_bytes,
          "Incorrect state check byte order");
    const auto done_bytes = raw(10, {0, 0, 0, 1, 255, 255, 255, 255});
    const auto done = std::get<RaceDone>(decode_message(done_bytes));
    check(done.tick == 1 && done.checksum == 0xffffffff && encode_message(done) == done_bytes, "Incorrect end state");
    const auto error = raw(11) + sized("Race full");
    check(encode_message(RaceError{"Race full"}) == error &&
          std::get<RaceError>(decode_message(error)).reason == "Race full", "Incorrect error reason");
}

void pause_messages() {
    for (bool paused : {false, true}) {
        const auto vote_bytes = raw(12, {0, 0, 0, 19, paused});
        const auto vote = std::get<PauseVote>(decode_message(vote_bytes));
        check(vote.round == 19 && vote.paused == paused && encode_message(vote) == vote_bytes,
              "Incorrect pause vote");
        const auto state_bytes = raw(13, {0, 0, 0, 19, 0, 1, 0xd4, 0xc0, paused});
        const auto state = std::get<PauseState>(decode_message(state_bytes));
        check(state.round == 19 && state.tick == 120000 && state.paused == paused &&
              encode_message(state) == state_bytes, "Incorrect pause transition");
    }
    const auto start_bytes = raw(13, {0, 0, 0, 0, 0, 0, 0, 0, 1});
    const auto start = std::get<PauseState>(decode_message(start_bytes));
    check(start.round == 0 && start.tick == 0 && start.paused && encode_message(start) == start_bytes,
          "Cannot pause before the first tick");
    const auto heartbeat_bytes = raw(14, {0, 0, 0, 19});
    const auto heartbeat = std::get<PauseHeartbeat>(decode_message(heartbeat_bytes));
    check(heartbeat.round == 19 && encode_message(heartbeat) == heartbeat_bytes, "Incorrect pause heartbeat");

    for (const auto& packet : {raw(12, {0, 0, 0, 0, 1}), start_bytes, heartbeat_bytes}) {
        const std::string_view bytes = packet;
        for (std::size_t length = 0; length < bytes.size(); ++length)
            reject([&] { decode_message(bytes.substr(0, length)); });
        reject([&] { decode_message(packet + '\0'); });
    }
    const auto later_vote = raw(12, {0, 0, 0, 20, 1});
    check(std::get<PauseVote>(decode_message(later_vote)).round == 20 &&
          encode_message(PauseVote{20, true}) == later_vote, "Pause vote rejected a live rematch round");
    const auto later_state = raw(13, {0, 0, 1, 0, 0, 0, 0, 0, 1});
    check(std::get<PauseState>(decode_message(later_state)).round == 256 &&
          encode_message(PauseState{256, 0, true}) == later_state, "Pause state truncated the live round");
    const auto later_heartbeat = raw(14, {255, 255, 255, 255});
    check(std::get<PauseHeartbeat>(decode_message(later_heartbeat)).round == 0xffffffff &&
          encode_message(PauseHeartbeat{0xffffffff}) == later_heartbeat, "Pause heartbeat truncated the live round");

    for (const auto& packet : {raw(12, {0, 0, 0, 0, 2}), raw(13, {0, 0, 0, 0, 0, 0, 0, 0, 255}),
                               raw(13, {0, 0, 0, 0, 0, 1, 0xd4, 0xc1, 1})})
        reject([&] { decode_message(packet); });
    reject([] { encode_message(PauseState{0, 120001, true}); });
}

void human_inputs() {
    const auto sample_bytes = raw(7, {0, 1, 0x23, 0x45, 0, 0xa5});
    const auto sample = std::get<InputTick>(decode_message(sample_bytes));
    const auto& keys = sample.input.keys;
    check(sample.tick == 0x12345 && keys.left && !keys.right && keys.forward && !keys.backward && !keys.cant &&
          keys.trick && !keys.jump && !keys.stick && sample.input.recover && encode_message(sample) == sample_bytes,
          "Lost simultaneous steer, forward, trick and recover");
    const auto field_bytes = raw(8, {0, 0, 0, 0, 0xff, 0, 1, 0, 2, 0, 4, 0, 8, 0, 16, 0, 32, 0, 64, 0, 128});
    const auto field = std::get<FieldTick>(decode_message(field_bytes));
    const auto& lanes = field.inputs;
    check(field.tick == 0 && field.disconnected == 0xff && lanes[0].keys.left && lanes[1].keys.right &&
          lanes[2].keys.forward && lanes[3].keys.backward && lanes[4].keys.cant && lanes[5].keys.trick &&
          lanes[6].keys.jump && lanes[7].recover && encode_message(field) == field_bytes,
          "Lost lane order, input flags or disconnect bits");
    for (unsigned bits = 0; bits <= 255; ++bits) {
        const auto packet = raw(7, {0, 0, 0, 0, 0, bits});
        check(encode_message(decode_message(packet)) == packet, "Suppressed a simultaneous key combination");
        const auto stick = raw(7, {0, 0, 0, 0, 1, bits, 0x80, 0, 0x7f, 0xff});
        if (bits & ~0xd0u) {
            reject([&] { decode_message(stick); });
            auto mixed = std::get<InputTick>(decode_message(packet));
            mixed.input.keys.stick = StickAxes{-32768, 32767};
            reject([&] { encode_message(mixed); });
        } else {
            const auto analog = std::get<InputTick>(decode_message(stick));
            check(analog.input.keys.stick == StickAxes{-32768, 32767} && encode_message(analog) == stick,
                  "Lost signed stick limits or joystick buttons");
        }
        const auto mouse = raw(7, {0, 0, 0, 0, 2, bits, 1, 0xff, 2, 1});
        if (bits & ~0xc0u) {
            reject([&] { decode_message(mouse); });
            auto mixed = std::get<InputTick>(decode_message(packet));
            mixed.input.keys.mouse = MouseAxes{511, 513};
            reject([&] { encode_message(mixed); });
        } else {
            const auto pointer = std::get<InputTick>(decode_message(mouse));
            const RiderInput expected{{.jump = bool(bits & 64), .mouse = MouseAxes{511, 513}}, bool(bits & 128)};
            check(pointer.input == expected && encode_message(pointer) == mouse,
                  "Changed near-center mouse counters or buttons");
        }
    }
}

void mouse_limits() {
    constexpr unsigned limit = MouseAxes::maximum;
    for (auto axes : {MouseAxes{0, limit}, MouseAxes{limit, 0}}) {
        InputTick sample{0, {{.mouse = axes}}};
        check(std::get<InputTick>(decode_message(encode_message(sample))).input == sample.input,
              "Lost mouse axis endpoints");
    }
    for (auto axes : {MouseAxes{limit + 1, 0}, MouseAxes{0, limit + 1}, MouseAxes{0xffff, 0xffff}}) {
        reject([&] { encode_message(InputTick{0, {{.mouse = axes}}}); });
        const unsigned x = axes.x, y = axes.y;
        const auto packet = raw(7, {0, 0, 0, 0, 2, 0, x >> 8, x & 255, y >> 8, y & 255});
        reject([&] { decode_message(packet); });
    }
    reject([] { encode_message(InputTick{0, {{.stick = StickAxes{}, .mouse = MouseAxes{}}}}); });
}

void mixed_field() {
    FieldTick field{7, 0x42};
    field.inputs[0].keys.stick = StickAxes{0, 0};
    field.inputs[2] = {{.cant = true, .jump = true, .stick = StickAxes{32767, -32768}}, true};
    field.inputs[3].keys.trick = true;
    field.inputs[4].keys.mouse = MouseAxes{512, 512};
    field.inputs[5] = {{.jump = true, .mouse = MouseAxes{0, 777}}, true};
    field.inputs[7].keys.stick = StickAxes{-2, 0x1234};
    const auto packet = raw(8, {0, 0, 0, 7, 0x42, 1, 0, 0, 0, 0, 0, 0, 0,
                                1, 0xd0, 0x7f, 0xff, 0x80, 0, 0, 32,
                                2, 0, 2, 0, 2, 0, 2, 0xc0, 0, 0, 3, 9, 0, 0,
                                1, 0, 0xff, 0xfe, 0x12, 0x34});
    check(encode_message(field) == packet, "Incorrect mixed field wire format");
    const auto decoded = std::get<FieldTick>(decode_message(packet));
    check(decoded.tick == 7 && decoded.disconnected == 0x42 && decoded.inputs == field.inputs,
          "Changed a centered stick, signed axis, button or lane in a mixed field");
    for (std::size_t length = 0; length < packet.size(); ++length)
        reject([&] { decode_message(std::string_view(packet).substr(0, length)); });
    reject([&] { decode_message(packet + '\0'); });
    field.inputs[0].keys.trick = true;
    reject([&] { encode_message(field); });
    auto invalid = packet;
    invalid[8] = 32;
    reject([&] { decode_message(invalid); });
}

void lobby_messages() {
    LobbyState lobby{rules, {{rider, true}}, 0};
    lobby.rules.edition = "Supreme Snowboarding";
    lobby.rules.capacity = 8;
    lobby.rules.ticks = 1;
    for (unsigned i = 1; i < 8; ++i) {
        auto other = rider;
        other.name = "Rider " + std::to_string(i);
        lobby.seats.push_back({other, i % 2 == 0});
    }
    lobby.local_lane = 7;
    const auto bytes = encode_message(lobby);
    const auto decoded = std::get<LobbyState>(decode_message(bytes));
    check(decoded.rules == lobby.rules && decoded.seats == lobby.seats && decoded.local_lane == 7,
          "Full lobby lost rules, seats, readiness or local lane");
    for (std::size_t size = 0; size < bytes.size(); ++size)
        reject([&] { decode_message(std::string_view(bytes).substr(0, size)); });
    reject([&] { decode_message(bytes + '\0'); });
    for (const std::string region : {"alpine", "forest", "village"}) {
        for (const std::string grade : {"easy", "medium", "hard"}) {
            lobby.rules.course = "data/levels/" + region + "/tracks/" + grade + "/resource_config.txt";
            for (const auto weather : {"day", "night", "cloudy", "sunset"}) {
                lobby.rules.weather = weather;
                check(std::get<LobbyState>(decode_message(encode_message(lobby))).rules == lobby.rules,
                      "Lost a downhill course or weather setting");
            }
        }
    }
}

void live_lobby_messages() {
    LobbyState lobby{rules, {{rider, false, 0x0102}}, max_race_players - 1, 302, 300};
    lobby.rules.capacity = max_race_players;
    lobby.rules.rounds = 1;
    for (unsigned i = 1; i < max_race_players; ++i) {
        auto other = rider;
        other.name = "Rider " + std::to_string(i);
        other.goofy = true;
        lobby.seats.push_back({other, i % 2 != 0});
    }
    lobby.seats.back().points = 0x0907;

    const auto header = raw(15) + sized(rules.edition) + sized(rules.course) + sized(rules.weather);
    std::string bytes = header + std::string{8, 1, 0, 1, '\xd4', '\xc0', 8, 7, 0, 0, 1, 0x2e, 0, 0, 1, 0x2c};
    for (unsigned i = 0; i < max_race_players; ++i) {
        bytes += seat_bytes(lobby.seats[i]);
        if (i == 0) bytes += std::string{0, 0, 1, 2};
        else if (i == lobby.local_lane) bytes += std::string{0, 0, 9, 7};
        else bytes.append(4, '\0');
    }
    check(encode_message(lobby) == bytes, "Incorrect live lobby fields or score byte order");
    const auto decoded = std::get<LobbyState>(decode_message(bytes));
    check(decoded.rules == lobby.rules && decoded.seats == lobby.seats && decoded.local_lane == lobby.local_lane &&
          decoded.revision == lobby.revision && decoded.completed_rounds == lobby.completed_rounds,
          "Live lobby lost a revision, completed round, seat, or score");

    for (std::size_t size = 0; size < bytes.size(); ++size)
        reject([&] { decode_message(std::string_view(bytes).substr(0, size)); });
    reject([&] { decode_message(bytes + '\0'); });
    auto packet = bytes;
    packet.replace(header.size() + 8, 4, 4, '\0');
    reject([&] { decode_message(packet); }); // A live revision cannot be zero.
    packet = bytes;
    packet.at(header.size() + 15) = 0x2e;
    reject([&] { decode_message(packet); }); // Completed rounds cannot catch up to the revision.
    packet = bytes;
    packet.replace(header.size() + 12, 4, 4, '\0');
    reject([&] { decode_message(packet); }); // Points must come from completed races.
    packet = bytes;
    packet.at(header.size() + 1) = 2;
    reject([&] { decode_message(packet); }); // Live rooms run one race at a time.
    packet = bytes;
    packet.at(packet.size() - 5) = 2;
    reject([&] { decode_message(packet); });

    auto invalid = lobby;
    invalid.completed_rounds = invalid.revision;
    reject([&] { encode_message(invalid); });
    invalid.completed_rounds = 0;
    reject([&] { encode_message(invalid); });
    invalid = lobby;
    invalid.rules.rounds = 2;
    reject([&] { encode_message(invalid); });
}

void live_ready_messages() {
    for (bool ready : {false, true}) {
        const auto bytes = raw(16, {ready, 0x80, 0, 0x12, 0x34});
        const auto decoded = std::get<SetReady>(decode_message(bytes));
        check(decoded.ready == ready && decoded.revision == 0x80001234 && encode_message(decoded) == bytes,
              "Live ready lost its flag or revision");
        for (std::size_t size = 0; size < bytes.size(); ++size)
            reject([&] { decode_message(std::string_view(bytes).substr(0, size)); });
        reject([&] { decode_message(bytes + '\0'); });
    }
    reject([] { decode_message(raw(16, {1, 0, 0, 0, 0})); });
    reject([] { decode_message(raw(16, {2, 0, 0, 0, 1})); });
}

void invalid_riders() {
    auto invalid = [](const JoinRace& join) {
        reject([&] { encode_message(join); });
        const auto& player = join.rider;
        const auto bytes = raw(1) + sized(join.edition) + sized(player.name) + sized(player.player) + sized(player.board) + '\0';
        reject([&] { decode_message(bytes); });
    };
    invalid({"Unknown", rider});
    auto bad = rider;
    for (const auto name : {"", "   ", " \u00a0", "\u00ad", "bad\n", "bad\x7f", "bad\xc2\x81", "\xc3", "\xc3X",
                            "\xc0\xaf", "\xff", "雪", "<b>", "A&B", "A|B", "x/y", "x\\y", "A:B", "A;B", "A\"B"}) {
        bad.name = name;
        invalid({rules.edition, bad});
    }
    bad.name = std::string("A\0B", 3);
    invalid({rules.edition, bad});
    bad.name.clear();
    for (int i = 0; i < 19; ++i) bad.name += "É";
    check(std::get<JoinRace>(decode_message(encode_message(JoinRace{rules.edition, bad}))).rider == bad,
          "Counted UTF-8 bytes instead of Latin-1 characters");
    bad.name += 'x';
    invalid({rules.edition, bad});
    bad = rider;
    for (const auto key : {"/data/characters/akiko/plrcnf.txt", "data/characters/../plrcnf.txt",
                           "data/characters//plrcnf.txt", "data/characters/Akiko/plrcnf.txt",
                           "data/characters/a/b/plrcnf.txt", "data/characters/a\\b/plrcnf.txt",
                           "data/characters/akiko/player.txt"}) {
        bad.player = key;
        invalid({rules.edition, bad});
    }
    bad = rider;
    bad.board = rider.player;
    invalid({rules.edition, bad});
    bad.board = "data/boards/" + std::string(256, 'a') + "/boardcnf.txt";
    reject([&] { encode_message(JoinRace{rules.edition, bad}); });
}

void invalid_lobby() {
    auto other = rider;
    other.name = "Ada";
    const LobbyState pair{rules, {{rider, false}, {other, true}}, 1};
    const auto bytes = encode_message(pair);
    const auto header = raw(2) + sized(rules.edition) + sized(rules.course) + sized(rules.weather);
    check(bytes == header + std::string{2, 20, 0, 1, '\xd4', '\xc0', 2, 1} +
                   seat_bytes(pair.seats[0]) + seat_bytes(pair.seats[1]), "Scheduled lobby wire layout changed");
    const auto decoded = std::get<LobbyState>(decode_message(bytes));
    check(decoded.revision == 0 && decoded.completed_rounds == 0 && decoded.seats == pair.seats,
          "Scheduled lobby acquired live state");
    auto scored = pair;
    scored.seats[0].points = 1;
    reject([&] { encode_message(scored); });
    scored = pair;
    scored.completed_rounds = 1;
    reject([&] { encode_message(scored); });
    auto invalid = [&](auto change, std::size_t offset, unsigned byte) {
        auto lobby = pair;
        change(lobby);
        reject([&] { encode_message(lobby); });
        auto packet = bytes;
        packet.at(header.size() + offset) = static_cast<char>(byte);
        reject([&] { decode_message(packet); });
    };
    for (unsigned capacity : {1, 9}) invalid([&](auto& l) { l.rules.capacity = capacity; }, 0, capacity);
    for (unsigned rounds : {0, 21}) invalid([&](auto& l) { l.rules.rounds = rounds; }, 1, rounds);
    invalid([](auto& l) { l.rules.ticks = 120001; }, 5, 0xc1);
    invalid([](auto& l) { l.seats.clear(); }, 6, 0);
    invalid([](auto& l) { l.seats.push_back(l.seats[0]); }, 6, 3);
    invalid([](auto& l) { l.local_lane = 2; }, 7, 2);
    auto lobby = pair;
    lobby.rules.ticks = 0;
    reject([&] { encode_message(lobby); });
    auto no_duration = bytes;
    no_duration.replace(header.size() + 2, 4, 4, '\0');
    reject([&] { decode_message(no_duration); });
    lobby = pair;
    lobby.seats[1].rider.name = rider.name;
    reject([&] { encode_message(lobby); });
    auto duplicate = bytes;
    duplicate.replace(bytes.find(sized(other.name)), 1 + other.name.size(), sized(rider.name));
    reject([&] { decode_message(duplicate); });
    lobby = pair;
    lobby.rules.weather = "storm";
    reject([&] { encode_message(lobby); });
    auto packet = bytes;
    packet.replace(packet.find("night"), 5, "storm");
    reject([&] { decode_message(packet); });
    lobby = pair;
    for (const std::string region : {"practice", "custom", "Village", "../forest"}) {
        lobby.rules.course = "data/levels/" + region + "/tracks/easy/resource_config.txt";
        reject([&] { encode_message(lobby); });
        packet = bytes;
        packet.replace(packet.find(sized(rules.course)), 1 + rules.course.size(), sized(lobby.rules.course));
        reject([&] { decode_message(packet); });
    }
    packet = bytes;
    packet.back() = 2;
    reject([&] { decode_message(packet); });
}

void oversized_lobby() {
    // Individually legal strings can still exceed the enclosing frame limit.
    LobbyState lobby{rules, {}, 0};
    lobby.rules.capacity = 8;
    auto packet = raw(2) + sized(rules.edition) + sized(rules.course) + sized(rules.weather);
    packet += std::string{8, 20, 0, 1, static_cast<char>(0xd4), static_cast<char>(0xc0), 8, 0};
    for (int i = 0; i < 8; ++i) {
        Racer large{"Racer " + std::to_string(i), "data/characters/" + std::string(228, 'a') + "/plrcnf.txt",
                    "data/boards/" + std::string(230, 'b') + "/boardcnf.txt"};
        lobby.seats.push_back({large, false});
        packet += sized(large.name) + sized(large.player) + sized(large.board) + '\0';
    }
    reject([&] { encode_message(lobby); });
    reject([&] { decode_message(packet); });
}

void malformed() {
    auto version = raw(4);
    ++version[0];
    reject([&] { decode_message(version); });
    version[0] = 2;
    reject([&] { decode_message(version); });
    version[0] = 7; // No remote contacts in this simulation.
    reject([&] { decode_message(version); });
    version[0] = 8; // No mouse input records.
    reject([&] { decode_message(version); });
    version[0] = 9; // Remote contacts used a different board width.
    reject([&] { decode_message(version); });
    version[0] = 10; // Different display height in remote snapshots.
    reject([&] { decode_message(version); });
    version[0] = 11; // Different fence placement and collision groups.
    reject([&] { decode_message(version); });
    version[0] = 12; // Different terrain borders and object fitting.
    reject([&] { decode_message(version); });
    version[0] = 14; // Different finish order and points for places four through six.
    reject([&] { decode_message(version); });
    version[0] = 15; // No local rider slowdown against predicted opponents.
    reject([&] { decode_message(version); });
    version[0] = 16; // Ignored level inclusion masks when loading collision objects.
    reject([&] { decode_message(version); });
    version[0] = 17; // No shared pause messages.
    reject([&] { decode_message(version); });
    version[0] = 18; // Different obstacle placement and contact order.
    reject([&] { decode_message(version); });
    version[0] = 19; // No live lobby messages; different board contacts.
    reject([&] { decode_message(version); });
    for (const auto& packet : {raw(0), raw(17), raw(255), raw(3, {2}), raw(4, {0}),
                               raw(7, {0, 1, 0xd4, 0xc1, 0, 0}),
                               raw(7, {0, 0, 0, 0, 3, 0, 0, 0, 0, 0}), raw(7, {0, 0, 0, 0, 255, 0}),
                               raw(7, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}),
                               raw(11, {255, 'a'}), raw(11, {0}), raw(11, {1, '\n'})})
        reject([&] { decode_message(packet); });
    reject([] { encode_message(InputTick{120001, {}}); });
    reject([] { encode_message(FieldTick{120001}); });
    reject([] { encode_message(StateCheck{120001, 0}); });
    reject([] { encode_message(RaceDone{120001, 0}); });
    reject([] { encode_message(RaceError{"   "}); });
    reject([] { encode_message(RaceError{"a\rb"}); });
    reject([] { encode_message(RaceError{std::string(256, 'a')}); });
}
} // namespace

int main() try {
    control_messages();
    pause_messages();
    human_inputs();
    mouse_limits();
    mixed_field();
    lobby_messages();
    live_lobby_messages();
    live_ready_messages();
    invalid_riders();
    invalid_lobby();
    oversized_lobby();
    malformed();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
