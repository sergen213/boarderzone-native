#include "network_session.hpp"
#include "snapshot.hpp"
#include <chrono>
#include <iostream>
#include <system_error>
#include <thread>

namespace {
using namespace boarder;
using namespace std::chrono_literals;

void require(bool ok, const char* reason) {
    if (!ok) throw std::logic_error(reason);
}

void until(auto complete) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!complete()) {
        if (std::chrono::steady_clock::now() >= deadline) throw std::logic_error("Race session stalled");
        std::this_thread::sleep_for(1ms);
    }
}

void expect_field(NetworkSession& session, const FieldTick& expected) {
    std::optional<FieldTick> frame;
    until([&] { frame = session.advance(); return frame.has_value(); });
    require(frame->tick == expected.tick && frame->disconnected == expected.disconnected &&
            frame->inputs == expected.inputs, "Pause changed the committed tick or its rider inputs");
}

FieldTick pause_field(unsigned tick) {
    FieldTick frame{tick};
    frame.inputs[0] = {{.stick = StickAxes{static_cast<std::int16_t>(tick), -16384}}};
    frame.inputs[1] = {{.jump = tick % 3 == 0, .stick = StickAxes{-8192, static_cast<std::int16_t>(tick)}},
                       tick == NetworkSession::check_interval + 3};
    frame.inputs[2] = {{.left = tick % 2 == 0, .right = tick % 2 != 0}};
    return frame;
}

void shared_pause(const Installation& game, NetworkOptions settings) {
    NetworkSession host(game, settings);
    host.ready(true);
    settings.host = false;
    settings.port = host.port();
    settings.rider.name = "Guest";
    NetworkSession guest(game, settings);
    until([&] { host.poll_lobby(); guest.poll_lobby(); return guest.lobby().seats.size() == 2; });
    settings.rider.name = "Other";
    auto other = std::make_unique<NetworkSession>(game, settings);
    until([&] {
        host.poll_lobby();
        guest.poll_lobby();
        other->poll_lobby();
        return other->lobby().seats.size() == 3;
    });
    guest.ready(true);
    other->ready(true);
    until([&] { host.poll_lobby(); return host.can_start(); });
    host.start();
    until([&] { return guest.poll_lobby() && other->poll_lobby(); });

    const auto each_rider = [&](auto action) {
        action(host);
        action(guest);
        if (other) action(*other);
    };
    const auto load_grid = [&] {
        each_rider([](auto& session) { session.loaded(123); });
        until([&] { return host.racing() && guest.racing() && (!other || other->racing()); });
    };
    const auto wait_pause = [&](bool paused) {
        until([&] {
            bool reached = true;
            each_rider([&](auto& session) {
                require(session.racing(), "Pause left the racing phase");
                reached &= session.paused() == paused;
            });
            return reached;
        });
    };
    const auto expect_hold = [&](unsigned submitted) {
        each_rider([&](auto& session) {
            require(!session.advance() && session.paused() && !session.can_submit() &&
                    session.next_input() == submitted, "Pause committed a frame or changed the input window");
        });
    };
    const auto queue = [&](const FieldTick& frame) {
        each_rider([&](auto& session) {
            require(session.next_input() == frame.tick, "Pause lost the local submission sequence");
            session.submit(frame.inputs[session.lobby().local_lane]);
        });
    };
    const auto commit = [&](const FieldTick& frame) {
        each_rider([&](auto& session) { expect_field(session, frame); });
    };

    load_grid();
    // Control polling cannot depend on an available local sample.
    host.request_pause(true);
    wait_pause(true);
    expect_hold(0);
    host.request_pause(false);
    wait_pause(false);
    guest.request_pause(true);
    guest.request_pause(true);
    wait_pause(true);
    expect_hold(0);
    host.request_pause(true);
    host.request_pause(true);
    expect_hold(0);
    host.request_pause(false);
    expect_hold(0); // The guest still has its menu open.
    guest.request_pause(false);
    wait_pause(false); // One release per rider undoes duplicated open votes.

    constexpr auto boundary = NetworkSession::check_interval;
    for (unsigned tick = 0; tick < boundary; ++tick) {
        const auto frame = pause_field(tick);
        queue(frame);
        commit(frame);
    }
    each_rider([](auto& session) { session.check(456); });
    constexpr unsigned end_of_window = boundary + 8;
    for (unsigned tick = boundary; tick < end_of_window; ++tick) queue(pause_field(tick));
    each_rider([](auto& session) {
        require(!session.can_submit(), "Did not fill the eight-sample window");
    });
    // The guest vote follows eight inputs; the host's state follows its checksum.
    guest.request_pause(true);
    wait_pause(true);
    expect_hold(end_of_window);
    guest.request_pause(false);
    wait_pause(false);
    for (unsigned tick = boundary; tick < end_of_window; ++tick) commit(pause_field(tick));

    other->request_pause(true);
    wait_pause(true);
    expect_hold(end_of_window);
    other.reset(); // No live lane still votes to hold the field.
    wait_pause(false);
    auto after_drop = pause_field(end_of_window);
    after_drop.disconnected = 4;
    after_drop.inputs[2] = {};
    queue(after_drop);
    commit(after_drop);

    host.finish(789);
    guest.request_pause(true); // In flight ahead of RaceDone, after the host's local finish.
    guest.finish(789);
    until([&] { return host.confirmed() && guest.confirmed(); });
    require(host.has_opponent() && guest.has_opponent() && !host.paused() && !guest.paused(),
            "A late vote leaked into the result or disconnected a finisher");
    load_grid();
    require(!host.paused() && !guest.paused(), "Rematch inherited an earlier pause");
    guest.request_pause(true);
    wait_pause(true);
    expect_hold(0);
    guest.request_pause(false);
    wait_pause(false);
    const FieldTick rematch{0, 4};
    queue(rematch);
    commit(rematch);
}

void invalid_pause(const Installation& game, NetworkOptions settings, const RaceMessage& invalid, bool in_lobby = false) {
    NetworkSession host(game, settings);
    host.ready(true);
    settings.host = false;
    settings.port = host.port();
    settings.rider.name = "Guest";
    NetworkSession guest(game, settings);
    until([&] { host.poll_lobby(); guest.poll_lobby(); return guest.lobby().seats.size() == 2; });
    guest.ready(true);

    auto raw = RaceLink::connect(settings.address, settings.port);
    settings.rider.name = "Raw";
    raw.send(encode_message(JoinRace{settings.rules.edition, settings.rider}));
    until([&] { host.poll_lobby(); return host.lobby().seats.size() == 3; });
    const auto received = [&](auto expected) {
        const auto packet = raw.receive();
        return packet && std::holds_alternative<decltype(expected)>(decode_message(*packet));
    };
    const auto reject = [&](auto pump) {
        raw.send(encode_message(invalid));
        until([&] { pump(); return received(RaceError{}); });
        require(!host.paused() && !guest.paused(), "Rejected pause traffic changed the shared state");
    };
    if (in_lobby) {
        reject([&] { host.poll_lobby(); });
        require(host.lobby().seats.size() == 2, "A lobby vote did not eject the offending rider");
        return;
    }

    raw.send(encode_message(SetReady{true}));
    until([&] { host.poll_lobby(); return host.can_start(); });
    host.start();
    until([&] { return guest.poll_lobby(); });
    until([&] { return received(LoadRace{}); });
    host.loaded(123);
    guest.loaded(123);
    raw.send(encode_message(RaceLoaded{123}));
    until([&] { return host.racing() && guest.racing(); });
    until([&] { return received(RaceStart{}); });

    reject([&] { host.racing(); });
    host.submit({});
    guest.submit({});
    const FieldTick surviving{0, 4};
    expect_field(host, surviving);
    expect_field(guest, surviving);
}

void rejected(auto work, std::string_view reason) {
    try { work(); }
    catch (const std::runtime_error& error) {
        if (std::string_view(error.what()).contains(reason)) return;
        throw;
    }
    throw std::logic_error("Invalid session state accepted");
}

void mismatched_grid(const Installation& game, NetworkOptions settings) {
    NetworkSession host(game, settings);
    settings.host = false;
    settings.port = host.port();
    settings.rider.name = "Guest";
    NetworkSession guest(game, settings);
    host.ready(true);
    until([&] { host.poll_lobby(); guest.poll_lobby(); return !guest.lobby().seats.empty(); });
    guest.ready(true);
    until([&] { host.poll_lobby(); guest.poll_lobby(); return host.can_start(); });
    host.start();
    until([&] { return guest.poll_lobby(); });
    guest.loaded(0);
    require(!host.racing() && !host.can_submit(), "Default checksum released an unloaded host");
    host.loaded(123);
    rejected([&] { until([&] { return host.racing(); }); }, "No connected rider");
    rejected([&] { until([&] { return guest.racing(); }); }, "synchronize starting grid");
}

void replace_closing_rider(const Installation& game, NetworkOptions settings) {
    settings.rules.capacity = 2;
    NetworkSession host(game, settings);
    host.ready(true);
    settings.host = false;
    settings.port = host.port();
    settings.rider.name = "Returning";
    // Accept the replacement connection first, but delay its Join until the
    // other connection has occupied the last seat and is about to leave.
    auto replacement = RaceLink::connect(settings.address, settings.port);
    until([&] { host.poll_lobby(); return replacement.flush(); });
    {
        NetworkSession original(game, settings);
        until([&] { host.poll_lobby(); original.poll_lobby(); return !original.lobby().seats.empty(); });
        original.ready(true);
        until([&] { host.poll_lobby(); original.poll_lobby(); return original.lobby().seats[1].ready; });
        original.ready(true); // A final ready status can be queued ahead of EOF.
    }
    replacement.send(encode_message(JoinRace{settings.rules.edition, settings.rider}));
    until([&] { return replacement.flush(); });
    host.start();
    require(!host.poll_lobby(), "A ready rider was replaced without confirming the new seat");
    std::optional<std::string> reply;
    until([&] { host.poll_lobby(); reply = replacement.receive(); return reply.has_value(); });
    const auto message = decode_message(*reply);
    const auto lobby = std::get_if<LobbyState>(&message);
    require(lobby && lobby->local_lane == 1 && lobby->seats[1].rider == settings.rider &&
            !lobby->seats[1].ready && !host.can_start(), "Closing rider blocked a fresh lobby seat");
    replacement.send(encode_message(SetReady{true}));
    until([&] { host.poll_lobby(); return host.can_start(); });
    host.start();
    require(host.poll_lobby(), "A replacement that confirmed readiness could not start");
}

void disconnect_during_load(const Installation& game, NetworkOptions settings) {
    NetworkSession host(game, settings);
    host.ready(true);
    settings.host = false;
    settings.port = host.port();
    {
        settings.rider.name = "Loaded";
        NetworkSession first(game, settings);
        settings.rider.name = "Loading";
        NetworkSession second(game, settings);
        const auto pump = [&] { host.poll_lobby(); first.poll_lobby(); second.poll_lobby(); };
        until([&] { pump(); return first.lobby().seats.size() == 3 && second.lobby().seats.size() == 3; });
        first.ready(true);
        second.ready(true);
        until([&] { pump(); return host.can_start(); });
        host.start();
        until([&] { return first.poll_lobby() && second.poll_lobby(); });
        host.loaded(123);
        first.loaded(123);
        require(!host.racing(), "Loaded rider started before the other rider");
    }
    rejected([&] { until([&] { return host.racing(); }); }, "No connected rider");
    require(!host.has_opponent(), "A departed rider still counted toward the countdown");
}

void run() {
    Workspace scratch(fs::temp_directory_path() / "network-session");
    NetworkOptions settings;
    settings.host = true;
    settings.port = 0;
    settings.rider = {"Zoë", "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt"};
    settings.rules = {"Boarder Zone", "data/levels/village/tracks/easy/resource_config.txt", "day", 3, 2, 400};
    for (const auto& key : {settings.rider.player, settings.rider.board, settings.rules.course}) {
        fs::create_directories((scratch.root / key).parent_path());
        write_new(scratch.root / key, "");
    }
    write_new(scratch.root / "boarderzone-edition.txt", "Boarder Zone\n");
    write_new(scratch.root / "data/characters/player_types.txt",
              "player {player_config_file=\"Data/Characters/AKIKO/plrcnf.txt\";};\n"
              "player {player_config_file=\"data/characters/ghost_1/plrcnf.txt\";};\n"
              "player {player_config_file=\"data/characters/keith/plrcnf.txt\";};\n"
              "preview {player_config_file=\"data/characters/mike/plrcnf.txt\";};\n");
    write_new(scratch.root / "data/boards/board_types.txt",
              "board {board_config_file=\"Data/Boards/BOARD_2/boardcnf.txt\";};\n"
              "board {board_config_file=\"data/boards/board_1/boardcnf.txt\";};\n"
              "board {board_config_file=\"data/boards/board_3/alternate.txt\";};\n"
              "board {board_config_file=\"data/boards/board_3/boardcnf.txt\";};\n");
    for (const auto* key : {"data/characters/keith/plrcnf.txt", "data/characters/mike/plrcnf.txt",
                            "data/boards/board_2/boardcnf.txt", "data/boards/board_3/alternate.txt",
                            "data/boards/board_3/boardcnf.txt", "data/boards/board_4/boardcnf.txt"}) {
        fs::create_directories((scratch.root / key).parent_path());
        write_new(scratch.root / key, "");
    }
    auto ghost = settings;
    ghost.rider.player = "data/characters/ghost_1/plrcnf.txt";
    fs::create_directories((scratch.root / ghost.rider.player).parent_path());
    write_new(scratch.root / ghost.rider.player, "");
    const Installation game(scratch.root);
    shared_pause(game, settings);
    invalid_pause(game, settings, PauseVote{0, true}, true); // A lobby rider cannot vote.
    invalid_pause(game, settings, PauseState{0, 0, true}); // Guest cannot publish shared state.
    invalid_pause(game, settings, PauseVote{1, true}); // A vote belongs to the current round.
    rejected([&] { NetworkSession invalid(game, ghost); }, "playable network rider");
    auto unlisted = settings;
    unlisted.rider.player = "data/characters/mike/plrcnf.txt";
    rejected([&] { NetworkSession invalid(game, unlisted); }, "Character not in");
    unlisted = settings;
    for (const auto* board : {"data/boards/board_3/boardcnf.txt", "data/boards/board_4/boardcnf.txt"}) {
        unlisted.rider.board = board;
        rejected([&] { NetworkSession invalid(game, unlisted); }, "Board not in");
    }
    mismatched_grid(game, settings);
    replace_closing_rider(game, settings);
    disconnect_during_load(game, settings);
    NetworkSession host(game, settings);
    settings.host = false;
    settings.port = host.port();
    host.ready(true);
    rejected([&] { host.start(); }, "ready");
    rejected([&] { host.loaded(123); }, "starting grid");
    {
        NetworkSession duplicate(game, settings);
        rejected([&] { until([&] { host.poll_lobby(); return duplicate.poll_lobby(); }); }, "name already in use");
    }
    settings.rider.name = "Guest";
    const auto reject_join = [&](const std::string& request) {
        auto link = RaceLink::connect(settings.address, settings.port);
        link.send(request);
        std::optional<std::string> response;
        until([&] { host.poll_lobby(); response = link.receive(); return response.has_value(); });
        require(std::holds_alternative<RaceError>(decode_message(*response)) && host.lobby().seats.size() == 1,
                "Incompatible join occupied a seat");
    };
    auto previous = encode_message(JoinRace{settings.rules.edition, settings.rider});
    --previous.front();
    reject_join(previous);
    reject_join(encode_message(JoinRace{"Supreme Snowboarding", settings.rider}));
    reject_join(encode_message(SetReady{true}));
    settings.rider = {"Guest", "data/characters/keith/plrcnf.txt", "data/boards/board_2/boardcnf.txt", true};
    NetworkSession guest(game, settings);
    const auto pump = [&] { host.poll_lobby(); guest.poll_lobby(); };
    until([&] { pump(); return !guest.lobby().seats.empty(); });
    require(guest.lobby().local_lane == 1 && guest.lobby().seats[0].rider.name == "Zoë" &&
            host.lobby().seats[1].rider == settings.rider && guest.lobby().seats == host.lobby().seats,
            "Character, board or stance changed between lobby seats");
    guest.ready(true);
    until([&] { pump(); return host.can_start() && guest.lobby().seats[1].ready; });
    rejected([&] { guest.start(); }, "ready");
    guest.ready(false);
    guest.poll_lobby(); // Flush the cancellation without advancing the host's cached lobby.
    host.start();
    require(!host.poll_lobby(), "A queued ready cancellation did not keep the race in the lobby");
    until([&] { pump(); return !host.can_start() && !guest.lobby().seats[1].ready; });
    guest.ready(true);
    settings.rider.name = "Leaving";
    auto other = std::make_unique<NetworkSession>(game, settings);
    until([&] { pump(); other->poll_lobby(); return other->lobby().seats.size() == 3; });
    require(!host.can_start() && !guest.can_start(), "Unready third player did not block start");
    other->ready(true);
    until([&] { pump(); other->poll_lobby(); return host.can_start() && other->lobby().seats[2].ready; });
    // Before Load the same name may rejoin, but readiness belongs to the old connection.
    other.reset();
    until([&] { pump(); return host.lobby().seats.size() == 2 && guest.lobby().seats.size() == 2; });
    other = std::make_unique<NetworkSession>(game, settings);
    until([&] { pump(); other->poll_lobby(); return other->lobby().seats.size() == 3; });
    require(!host.can_start() && !other->lobby().seats[2].ready, "Returning rider inherited ready state");
    other->ready(true);
    until([&] { pump(); other->poll_lobby(); return host.can_start(); });
    host.start();
    guest.ready(false); // Sent before the guest receives Load, but too late to change the frozen roster.
    until([&] { return host.poll_lobby() && guest.poll_lobby() && other->poll_lobby(); });
    for (unsigned round = 0; round < 2; ++round) {
        host.loaded(123);
        require(!host.racing(), "A previous round released the guest load barrier");
        guest.loaded(123);
        if (other) {
            require(!host.racing(), "Countdown advanced before final load");
            other->loaded(123);
        }
        until([&] { return host.racing() && guest.racing() && (!other || other->racing()); });
        if (other) {
            const RiderInput mixed{{.trick = true, .stick = StickAxes{0, 0}}};
            rejected([&] { host.submit(mixed); }, "Invalid joystick");
            rejected([&] { guest.submit(mixed); }, "Invalid joystick");
            const RiderInput center{{.stick = StickAxes{0, 0}}};
            const RiderInput held{{.cant = true, .jump = true, .stick = StickAxes{-32768, 32767}}, true};
            const RiderInput leaving{{.stick = StickAxes{32767, -32768}}};
            host.submit(center);
            guest.submit(held);
            other->submit(leaving);
            for (auto* session : {&host, &guest, other.get()}) {
                std::optional<FieldTick> frame;
                until([&] { frame = session->advance(); return frame.has_value(); });
                require(frame->tick == 0 && !frame->disconnected && frame->inputs[0] == center &&
                        frame->inputs[1] == held && frame->inputs[2] == leaving, "Joystick samples changed in transit");
            }
            other.reset();
        }
        host.submit({{.left = true}});
        rejected([&] { host.loaded(123); }, "starting grid");
        require(!host.advance(), "Host predicted a missing guest input");
        guest.submit({{.trick = true, .jump = true}, true});
        std::optional<FieldTick> frame;
        until([&] { frame = host.advance(); return frame.has_value(); });
        require(frame->disconnected == 4 && frame->inputs[1].recover && frame->inputs[2] == RiderInput{},
                "Disconnect changed live lane numbering or retained joystick input");
        until([&] { frame = guest.advance(); return frame.has_value(); });
        require(frame->tick == (round ? 0u : 1u) && frame->disconnected == 4 &&
                frame->inputs[0] == RiderInput{{.left = true}} &&
                frame->inputs[1] == RiderInput{{.trick = true, .jump = true}, true} && frame->inputs[2] == RiderInput{},
                "Host and guest applied different controls");
        if (!round) {
            // After Load the roster is frozen, including the disconnected lane.
            try {
                auto retry = RaceLink::connect(settings.address, settings.port);
                until([&] { return retry.flush(); });
                throw std::logic_error("Race accepted a new connection after Load");
            } catch (const std::system_error& error) {
                if (error.code() != std::errc::connection_refused) throw;
            }
            const RiderInput invalid{{.cant = true, .mouse = MouseAxes{512, 512}}};
            rejected([&] { host.submit(invalid); }, "Invalid mouse");
            rejected([&] { guest.submit(invalid); }, "Invalid mouse");
            const RiderInput near_center{{.mouse = MouseAxes{513, 511}}};
            const RiderInput edge{{.jump = true, .mouse = MouseAxes{0, MouseAxes::maximum}}, true};
            host.submit(near_center);
            guest.submit(edge);
            for (auto* session : {&host, &guest}) {
                until([&] { frame = session->advance(); return frame.has_value(); });
                require(frame->tick == 2 && frame->disconnected == 4 && frame->inputs[0] == near_center &&
                        frame->inputs[1] == edge && frame->inputs[2] == RiderInput{},
                        "Mouse counters, buttons or lane assignment changed in transit");
            }
            guest.submit({{.right = true}}); // Already queued when everybody finishes early.
            host.finish(456);
            require(!host.can_submit() && !host.confirmed(), "A local finish closed the whole round");
            rejected([&] { host.loaded(123); }, "starting grid");
            guest.finish(456);
            until([&] { return host.confirmed(); });
            until([&] { return guest.confirmed(); });
            require(host.confirmed() && guest.confirmed(), "Result confirmation was consumed twice");
        } else {
            host.check(123);
            guest.check(124);
            rejected([&] { until([&] { return bool(guest.advance()); }); }, "diverged at tick 1");
        }
    }
}
} // namespace

int main() {
    try { run(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
