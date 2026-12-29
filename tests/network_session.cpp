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
            frame->inputs == expected.inputs, "Race committed an unexpected tick, disconnect mask or rider input");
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

void last_opponent_loss(const Installation& game, NetworkOptions settings) {
    const auto with_pair = [&](auto exercise) {
        auto host = std::make_unique<NetworkSession>(game, settings);
        auto joining = settings;
        joining.host = false;
        joining.port = host->port();
        joining.rider.name = "Guest";
        auto guest = std::make_unique<NetworkSession>(game, joining);
        host->ready(true);
        until([&] { host->poll_lobby(); guest->poll_lobby(); return !guest->lobby().seats.empty(); });
        guest->ready(true);
        until([&] { host->poll_lobby(); return host->can_start(); });
        host->start();
        until([&] { return guest->poll_lobby(); });
        host->loaded(123);
        guest->loaded(123);
        until([&] { return host->racing() && guest->racing(); });
        exercise(host, guest);
    };

    with_pair([](auto& host, auto& guest) {
        guest->request_pause(true);
        until([&] { host->racing(); guest->racing(); return host->paused() && guest->paused(); });
        guest.reset();
        rejected([&] {
            until([&] { host->racing(); return !host->has_opponent(); });
        }, "Last network rider disconnected during the race");
    });
    for (bool sent_done : {false, true}) {
        with_pair([&](auto& host, auto& guest) {
            host->finish(456);
            if (sent_done) guest->finish(456);
            guest.reset();
            rejected([&] { until([&] { return host->confirmed(); }); }, "disconnected during result confirmation");
        });
    }
    with_pair([](auto& host, auto& guest) {
        host->finish(456);
        guest->finish(457);
        rejected([&] { until([&] { return host->confirmed(); }); }, "disconnected during result confirmation");
        rejected([&] { until([&] { return guest->confirmed(); }); }, "result out of sync");
    });
    with_pair([](auto& host, auto& guest) {
        host->finish(456);
        guest->finish(456);
        until([&] { return host->confirmed(); });
        host.reset(); // A valid acknowledgement received before EOF still confirms the round.
        until([&] { return guest->confirmed(); });
    });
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
void live_rematch(const Installation& game, NetworkOptions settings, const std::string& next_course) {
    settings.live_room = true;
    settings.rules.rounds = 1;
    NetworkSession host(game, settings);
    const auto port = host.port();
    settings.host = false;
    settings.port = port;
    settings.rider.name = "Returning";
    {
        auto scheduled = settings;
        scheduled.live_room = false;
        NetworkSession guest(game, scheduled);
        rejected([&] {
            until([&] { host.poll_lobby(); return guest.poll_lobby(); });
        }, "join it from the original game menu");
    }

    auto returning = std::make_unique<NetworkSession>(game, settings);
    until([&] { host.poll_lobby(); returning->poll_lobby(); return !returning->lobby().seats.empty(); });
    auto survivor_options = settings;
    survivor_options.rider.name = "Survivor";
    NetworkSession survivor(game, survivor_options);
    const auto pump_lobby = [&] {
        bool idle = !host.poll_lobby();
        idle &= !survivor.poll_lobby();
        idle &= !returning->poll_lobby();
        require(idle, "Live room started without an explicit host action");
    };
    until([&] { pump_lobby(); return survivor.lobby().seats.size() == 3 && returning->lobby().seats.size() == 3; });
    require(returning->lobby().local_lane == 1 && survivor.lobby().local_lane == 2,
            "Expected the departing rider ahead of the survivor in the starting roster");
    const auto run_round = [&](bool check_pause) {
        const auto starting_lane = survivor.lobby().local_lane;
        host.start();
        until([&] { return returning->poll_lobby() && survivor.poll_lobby(); });
        require(!host.can_start(), "Live room still exposes Start while loading");
        host.loaded(123);
        returning->loaded(123);
        require(!host.racing(), "A previous load released the rematch countdown");
        survivor.loaded(123);
        until([&] { return host.racing() && returning->racing() && survivor.racing(); });
        if (check_pause) {
            returning->request_pause(true);
            until([&] {
                host.racing();
                returning->racing();
                survivor.racing();
                return host.paused() && returning->paused() && survivor.paused();
            });
            returning->request_pause(false);
            until([&] {
                host.racing();
                returning->racing();
                survivor.racing();
                return !host.paused() && !returning->paused() && !survivor.paused();
            });
        } else {
            rejected([&] { RaceListener competing(settings.address, port, {}); }, "Bind race listener");
        }
        for (auto* session : {&host, returning.get(), &survivor}) session->submit({});
        for (auto* session : {&host, returning.get(), &survivor}) expect_field(*session, FieldTick{0});
        host.finish(456);
        returning->finish(456);
        if (!check_pause) {
            // Lane 1 sends Done then leaves while the host still awaits lane 2.
            require(!host.confirmed(), "Results confirmed while a rider still owed its checksum");
            returning.reset();
        }
        survivor.finish(456);
        until([&] { return host.confirmed() && survivor.confirmed() && (!returning || returning->confirmed()); });
        require(host.lobby().seats.size() == 3 && survivor.lobby().local_lane == starting_lane &&
                host.lobby().seats[starting_lane].rider == survivor_options.rider,
                "Results stopped using the frozen starting lanes");
    };

    host.ready(true);
    survivor.ready(true);
    returning->ready(true);
    until([&] { pump_lobby(); return host.can_start(); });
    run_round(false);
    rejected([&] { host.loaded(123); }, "No new starting grid");
    const std::array<unsigned, max_race_players> totals{6, 4, 10};
    survivor.return_to_lobby(totals);
    rejected([&] { survivor.ready(true); }, "No open lobby seat");
    host.return_to_lobby(totals);
    until([&] {
        require(!host.poll_lobby() && !survivor.poll_lobby(), "Confirmed race automatically rematched");
        return survivor.lobby().seats.size() == 2;
    });
    require(host.port() == port && survivor.lobby().local_lane == 1 &&
            survivor.lobby().seats[1].points == 10 && host.lobby().seats[0].points == 6 && !host.can_start(),
            "The live room lost its endpoint, surviving scores, or fresh readiness");

    returning = std::make_unique<NetworkSession>(game, settings); // Same name does not regain the old seat's points.
    until([&] { pump_lobby(); return returning->lobby().seats.size() == 3; });
    require(returning->lobby().local_lane == 2 && returning->lobby().seats[2].points == 0 &&
            returning->lobby().seats[1].points == 10 && returning->lobby().completed_rounds == 1,
            "A late join inherited a prior score or missed the live standings");

    survivor.ready(true); // Sent on the old course revision, before the host receives it.
    rejected([&] { host.select_course(next_course, "invalid"); }, "Unsupported race weather");
    host.select_course(next_course, "night");
    host.ready(true);
    until([&] {
        pump_lobby();
        return returning->lobby().rules.course == next_course && survivor.lobby().rules.course == next_course;
    });
    returning->ready(true);
    until([&] { pump_lobby(); return host.lobby().seats[2].ready; });
    require(!host.can_start() && !survivor.lobby().seats[1].ready && survivor.lobby().rules.weather == "night",
            "Readiness for the previous course leaked into the changed track");
    survivor.ready(true);
    until([&] { pump_lobby(); return host.can_start(); });
    run_round(true); // The late rider must use this round's serial when voting to pause.
    const std::array<unsigned, max_race_players> next_totals{16, 16, 4};
    host.return_to_lobby(next_totals);
    returning->return_to_lobby(next_totals);
    survivor.return_to_lobby(next_totals);
    until([&] { pump_lobby(); return survivor.lobby().seats.size() == 3 && returning->lobby().seats.size() == 3; });
    require(survivor.lobby().completed_rounds == 2 && survivor.lobby().seats[0].points == 16 &&
            survivor.lobby().seats[1].points == 16 && survivor.lobby().seats[2].points == 4 && !host.can_start(),
            "Second results did not preserve cumulative scores across the new starting lanes");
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
    const std::string next_course = "data/levels/forest/tracks/easy/resource_config.txt";
    for (const auto* key : {"data/characters/keith/plrcnf.txt", "data/characters/mike/plrcnf.txt",
                            "data/boards/board_2/boardcnf.txt", "data/boards/board_3/alternate.txt",
                            "data/boards/board_3/boardcnf.txt", "data/boards/board_4/boardcnf.txt", next_course.c_str()}) {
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
    last_opponent_loss(game, settings);
    live_rematch(game, settings, next_course);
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
