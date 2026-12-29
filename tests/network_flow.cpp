#include "network_field.hpp"
#include "network_flow.hpp"
#include "network_picker.hpp"
#include "network_summary.hpp"
#include "race_menu.hpp"
#include "ride_script.hpp"
#include <QApplication>
#include <QCheckBox>
 #include <QDialogButtonBox>
 #include <QFile>
 #include <QKeyEvent>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <thread>

namespace {
 using namespace boarder;
 using namespace std::chrono_literals;
 using nlohmann::json;
 using Action = NetworkFlow::Action;

void require(bool ok, const char* why) {
    if (!ok) throw std::logic_error(why);
}
int control(const auto& panel, std::string_view id) {
    const auto& controls = panel.page().controls;
    const auto it = std::ranges::find(controls, id, &MenuSelectionControl::id);
    if (it == controls.end()) throw std::logic_error("Missing control: " + std::string(id));
    return int(it - controls.begin());
}
int target(const auto& panel, std::string_view id) {
    const int index = control(panel, id);
    const auto area = panel.focus_bounds(index);
    if (area.isEmpty() || panel.hit(area.center()) != index) throw std::logic_error("Unreachable: " + std::string(id));
    return index;
}
void until(auto complete, const char* stalled = "Lobby stalled") {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!complete()) {
        if (std::chrono::steady_clock::now() >= deadline) throw std::logic_error(stalled);
        std::this_thread::sleep_for(1ms);
    }
}
void endpoint(NetworkFlow& flow, int port, bool cancel = false, const char* discovery = "") {
    // Always edit on the real modal dialog. No public listener or LAN search.
    bool rejected = false, private_access = false, scheduled_rounds = false;
    QTimer::singleShot(0, [&] {
        auto* editor = QApplication::activeModalWidget();
        auto* buttons = editor->findChild<QDialogButtonBox*>();
        auto* address = editor->findChild<QLineEdit*>();
        for (auto* field : editor->findChildren<QLineEdit*>())
            if (field->accessibleName() == (port ? "Host IP" : "Bind IP")) address = field;
        address->setText("bad-ip");
        buttons->button(QDialogButtonBox::Ok)->click();
        if (!editor->isVisible()) return;
        rejected = true;
        address->setText("127.0.0.2");
        for (auto* field : editor->findChildren<QLineEdit*>())
            if (field->accessibleName() == "Discovery IP") field->setText(discovery);
        for (auto* field : editor->findChildren<QSpinBox*>()) {
            if (field->accessibleName().endsWith("port")) field->setValue(port);
            scheduled_rounds |= field->accessibleName() == "Rounds";
        }
        if (auto* advertise = editor->findChild<QCheckBox*>()) {
            advertise->click(); // Reopening a private host keeps this control disabled.
            for (auto* field : editor->findChildren<QLineEdit*>())
                if (field->accessibleName() == "Private allowlist") field->setText("127.0.0.1, 127.0.0.2");
            private_access = !advertise->isChecked() && !advertise->isEnabled();
        }
        buttons->button(cancel ? QDialogButtonBox::Cancel : QDialogButtonBox::Ok)->click();
        if (editor->isVisible()) buttons->button(QDialogButtonBox::Cancel)->click();
    });
    const auto result = flow.choose(nullptr, target(flow, "connection_settings"));
    require(rejected, "Accepted a nonnumeric connection address");
    require(port || private_access, "Private host still advertises");
    require(!scheduled_rounds, "Original-menu connection settings offer scheduled rounds");
    require(result == (cancel ? Action::update : Action::page), "Connection settings rejected");
}
void check_pause_recording(const Installation& game, const LobbyState& lobby, const fs::path& work) {
    // A short time limit lets real fields finish without running a whole descent.
    // Hold just after a periodic check, with a one-shot recovery already queued.
    constexpr unsigned pause_tick = 4 * NetworkSession::check_interval;
    NetworkOptions options;
    options.host = true;
    options.port = 0;
    options.rules = lobby.rules;
    options.rules.rounds = 2;
    options.rules.ticks = pause_tick + 16;
    options.rider = lobby.seats.at(0).rider;
    NetworkSession host(game, options);
    options.host = false;
    options.port = host.port();
    options.rider = lobby.seats.at(1).rider;
    NetworkSession guest(game, options);
    host.ready(true);
    const auto poll_lobby = [&] { host.poll_lobby(); return guest.poll_lobby(); };
    until([&] { poll_lobby(); return !guest.lobby().seats.empty(); });
    guest.ready(true);
    until([&] { poll_lobby(); return host.can_start(); });
    host.start();
    until(poll_lobby, "Timed race did not load");

    const auto& rules = host.lobby().rules;
    const std::array sessions{&host, &guest};
    const RideCommand host_commands[]{{pause_tick - 8, {.left = true}, false}, {pause_tick + 9, {}, false}};
    const RideCommand guest_commands[]{{pause_tick - 8, {.right = true}, false},
                                       {pause_tick, {.right = true}, true}, {pause_tick + 9, {}, false}};
    const auto run = [&](bool with_pause) {
        const auto make_ride = [&](unsigned lane) {
            const auto& rider = host.lobby().seats.at(lane).rider;
            return LiveRide(game, rules.course, rider.player, rider.board, rules.weather,
                            false, RaceDistance::Full, rider.goofy);
        };
        auto host_ride = make_ride(0), guest_ride = make_ride(1);
        NetworkField home(game, host.lobby(), host_ride), away(game, guest.lobby(), guest_ride);
        const std::array fields{&home, &away};
        const auto identity = [&](unsigned lane) {
            const auto& rider = host.lobby().seats.at(lane).rider;
            return RideIdentity{.edition = rules.edition, .course = rules.course, .player = rider.player,
                                .board = rider.board, .weather = rules.weather, .goofy = rider.goofy,
                                .network = RideIdentity::NetworkSeat{lane, 2}};
        };
        const auto suffix = with_pause ? "-paused.jsonl" : "-continuous.jsonl";
        const std::array logs{work / (std::string("host") + suffix), work / (std::string("guest") + suffix)};
        std::array recorders{RideRecorder(logs[0], identity(0)), RideRecorder(logs[1], identity(1))};
        std::array scripts{RideScriptCursor(host_commands), RideScriptCursor(guest_commands)};
        const auto synchronize = [&](auto send) {
            for (unsigned lane = 0; lane < sessions.size(); ++lane)
                (sessions[lane]->*send)(fields[lane]->checksum());
        };
        synchronize(&NetworkSession::loaded);
        until([&] { return host.racing() && guest.racing(); }, "Riders did not start");
        for (unsigned tick = 0; tick < rules.ticks; ++tick) {
            FieldTick sent{tick};
            for (unsigned lane = 0; lane < sessions.size(); ++lane) {
                auto& session = *sessions[lane];
                require(session.next_input() == tick && session.can_submit(), "Wrong next input tick");
                auto& input = sent.inputs[lane];
                scripts[lane].apply(tick, input.keys, input.recover);
                session.submit(input);
            }
            if (with_pause && tick == pause_tick) {
                const auto set_pause = [&](bool paused) {
                    host.request_pause(paused);
                    until([&] {
                        return host.racing() && guest.racing() && host.paused() == paused && guest.paused() == paused;
                    }, paused ? "Riders did not pause" : "Riders did not resume");
                };
                set_pause(true);
                require(!host.advance() && !guest.advance(), "A field tick committed during the pause");
                require(!host.can_submit() && !guest.can_submit() &&
                            host.next_input() == tick + 1 && guest.next_input() == tick + 1,
                        "Pause changed the submitted input window");
                set_pause(false);
            }
            for (unsigned lane = 0; lane < sessions.size(); ++lane) {
                until([&] {
                    const auto frame = sessions[lane]->advance();
                    if (!frame) return false;
                    require(frame->tick == tick && !frame->disconnected && frame->inputs == sent.inputs,
                            "Committed field inputs changed");
                    const auto& local = frame->inputs[lane];
                    recorders[lane].record(frame->tick, local.keys, local.recover);
                    fields[lane]->step(*frame);
                    return true;
                }, "Timed race stopped committing field ticks");
            }
            if (!home.finished() && home.tick() % NetworkSession::check_interval == 0)
                synchronize(&NetworkSession::check);
        }
        require(home.finished() && away.finished() && home.tick() == rules.ticks && away.tick() == home.tick(),
                "Riders finished with different tick counts");
        synchronize(&NetworkSession::finish);
        until([&] { return host.confirmed() && guest.confirmed(); }, "Timed race did not confirm");
        const auto checksum = home.checksum();
        require(checksum == away.checksum() && host.has_opponent() && guest.has_opponent(),
                "Peers did not confirm the same field");
        require(guest_ride.report().at("manual_recoveries") == 1, "Guest recovery was lost or repeated in the field");

        std::array<std::vector<RideCommand>, 2> recordings;
        for (unsigned lane = 0; lane < sessions.size(); ++lane) {
            recorders[lane].finish();
            std::string first;
            std::getline(std::ifstream(logs[lane]), first);
            require(nlohmann::json::parse(first).at("ticks") == fields[lane]->tick(),
                    "Recording length did not match committed ticks");
            recordings[lane] = read_ride_script(logs[lane], identity(lane));
        }
        const auto recovery = std::ranges::find(recordings[1], true, &RideCommand::recover);
        require(recovery != recordings[1].end() && recovery->tick == pause_tick,
                "Recording did not retain the queued recovery tick");
        return std::pair{checksum, std::move(recordings)};
    };
    const auto [continuous_checksum, continuous] = run(false);
    const auto [paused_checksum, paused] = run(true);
    require(continuous_checksum == paused_checksum, "Pause changed the confirmed field checksum");
    for (unsigned lane = 0; lane < sessions.size(); ++lane)
        require(std::ranges::equal(continuous[lane], paused[lane], [](const RideCommand& first, const RideCommand& second) {
            return first.tick == second.tick && first.keys == second.keys && first.recover == second.recover;
        }), "Pause changed the committed ride recording");
}

struct ConfirmedRound {
    json report;
    std::array<unsigned, max_race_players> totals{};
};

ConfirmedRound finish_short_round(const fs::path& root, const fs::path& work,
                                  NetworkSession& host, NetworkSession& guest, unsigned winner) {
    const auto& lobby = host.lobby();
    // Use the short Village Easy gate layout from the field tests instead of
    // scripted descents. Place the next winner nearer the gate, not in a new seat.
    const auto overlay = work / (winner ? "return-grid" : "opening-grid");
    const auto course = overlay / course_content_directory(lobby.rules.course);
    fs::create_directories(course);
    {
        std::ofstream markers(course / "object_data.txt");
        for (unsigned lane = 0; lane < 2; ++lane)
            markers << "Player_Start_Location { loc={" << (lane == winner ? "728,0,225" : "734,0,222") << "}; };";
        markers << "Start_Point { loc={731,0,225.1}; }; Finish_Point { loc={731,0,226.3}; };";
    }
    const Installation game(root, {overlay});
    const auto make_ride = [&](const LobbyState& state) {
        const auto& rider = state.seats.at(state.local_lane).rider;
        return LiveRide(game, state.rules.course, rider.player, rider.board, state.rules.weather,
                        false, RaceDistance::Full, rider.goofy);
    };
    auto home_ride = make_ride(lobby), away_ride = make_ride(guest.lobby());
    NetworkField home(game, lobby, home_ride), away(game, guest.lobby(), away_ride);
    const auto initial = home.checksum();
    require(initial == away.checksum(), "Peers loaded different starting grids");
    host.loaded(initial);
    require(!host.racing() && !guest.racing(), "Countdown released without both fresh load acknowledgements");
    guest.loaded(initial);
    until([&] {
        const bool home_ready = host.racing(), away_ready = guest.racing();
        return home_ready && away_ready;
    }, "Both fresh load acknowledgements did not release the countdown");

    const auto tick = [](NetworkSession& session, NetworkField& field) {
        if (field.finished()) return;
        if (session.can_submit()) session.submit({});
        if (const auto frame = session.advance()) {
            require(!frame->disconnected, "A rider left during the short round");
            field.step(*frame);
            if (field.finished()) session.finish(field.checksum());
            else if (field.tick() % NetworkSession::check_interval == 0) session.check(field.checksum());
        }
    };
    until([&] {
        tick(host, home);
        tick(guest, away);
        const bool home_confirmed = home.finished() && host.confirmed();
        const bool away_confirmed = away.finished() && guest.confirmed();
        return home_confirmed && away_confirmed;
    }, "Two-sided short round did not confirm");
    auto field = home.report();
    require(field == away.report() && host.has_opponent() && guest.has_opponent(),
            "Peers confirmed different awards or lost a rider");

    ConfirmedRound result;
    auto standings = json::array();
    for (const auto& rider : field.at("riders"))
        result.totals.at(rider.at("lane").get<unsigned>()) = rider.at("points").get<unsigned>();
    for (unsigned lane = 0; lane < lobby.seats.size(); ++lane) {
        const auto& seat = lobby.seats.at(lane);
        result.totals.at(lane) += seat.points;
        standings.push_back({{"lane", lane}, {"name", seat.rider.name}, {"points", result.totals.at(lane)}});
    }
    std::stable_sort(standings.begin(), standings.end(), [](const json& a, const json& b) {
        return a.at("points") > b.at("points");
    });
    result.report = {{"aborted", false}, {"course", lobby.rules.course}, {"weather", lobby.rules.weather},
                     {"room_round", lobby.completed_rounds + 1},
                     {"rounds", json::array({{{"confirmed", true}, {"field", std::move(field)}}})},
                     {"standings", std::move(standings)}};
    return result;
}

void check_installation(const fs::path& root, const fs::path& work, const char* capture) {
    Installation game(root);
    const auto strings = menu_strings(game);
    MenuSprites sprites;
    MenuFont font(game, {});
     NetworkOptions direct;
     const auto direct_address = direct.address;
     NetworkPicker list(game, font, sprites, strings, direct);
     std::vector<ListedRace> races;
     for (int i = 0; i < 16; ++i)
         races.push_back({"127.0.0.2", std::uint16_t(30000 + i), "Zoëÿ", "data/levels/village/tracks/easy/resource_config.txt", 1, 2});
     list.discovered(std::move(races));
     const auto pick = [&](const char* id) { return list.choose(target(list, id), direct); };
     pick("Game_Prev");
     require(pick("ID_BACK") == NetworkPicker::Action::back &&
             direct.address == direct_address && direct.port == default_race_port,
             "Back from an advertised game committed its endpoint");
     pick("ID_OK");
     require(direct.address == "127.0.0.2" && direct.port == 30015, "Last advertised game not selectable");
    const auto plate = list.focus_bounds(control(list, "Game_List"));
    list.choose(list.hit(plate.topLeft() + QPointF(20, 16)), direct);
    pick("ID_OK");
    require(direct.port == 30012, "Second-page click selected a game from page one");
     list.discovered({});
     pick("ID_OK");
     require(direct.address == direct_address && direct.port == default_race_port,
             "Direct entry inherited a stale advertised endpoint");

    NetworkFlow host(game, font, sprites, strings, true), guest(game, font, sprites, strings, false);
    const auto choose = [](auto& flow, const char* id) { return flow.choose(nullptr, target(flow, id)); };
    const auto next = [](RaceMenu& menu) { return menu.choose(target(menu, "ID_OK")); };
    using MenuAction = RaceMenu::Action;
    using KeyAction = RaceMenu::KeyAction;
    const auto key = [](RaceMenu& menu, int focus, int code, const QString& text = {}) {
        QKeyEvent event(QEvent::KeyPress, code, Qt::NoModifier, text);
        return menu.edit(event, focus);
    };
    QSettings prefs("boarderzone-native", "viewer");
    const auto* host_name = "originalMenu/network/hostName";
    const auto* guest_name = "originalMenu/network/guestName";
    const auto* solo_name = "originalMenu/name";
    prefs.setValue(solo_name, "SoloRider");
    {
        RaceMenu first_host(game, root, font, sprites, strings, host.sequence(), false);
        RaceMenu first_guest(game, root, font, sprites, strings, guest.sequence(), false);
        require(first_host.new_player().name == "Host" && first_guest.new_player().name == "Guest",
                "First visit exposed a login or borrowed the solo name");
    }
    constexpr auto saved_host = "ÄccentedÿFormerName";
    prefs.setValue(host_name, QString::fromUtf8(saved_host));
    prefs.setValue(guest_name, "Visitor");
    const auto check_draft = [&](bool master, const char* setting, const char* saved, const char* shortened) {
        NetworkFlow visit(game, font, sprites, strings, master);
        const auto rider_page = [&] {
            require(choose(visit, "ID_OK") == Action::select, "Missing network rider page on reentry");
            return RaceMenu(game, root, font, sprites, strings, visit.sequence(), false, {}, &visit.player_name_draft());
        };
        {
            auto cancelled = rider_page();
            const int field = target(cancelled, "ID_NET_PLAYER_NAME");
            require(key(cancelled, field, Qt::Key_Backspace) == KeyAction::typed &&
                    cancelled.new_player().name == shortened,
                    "Focusing the name normalized its saved spelling");
            if (master) {
                require(key(cancelled, field, Qt::Key_X, "x") == KeyAction::typed &&
                        cancelled.new_player().name == shortened,
                        "A long saved nickname allowed more input before being shortened");
            }
            require(cancelled.choose(target(cancelled, "ID_BACK")) == MenuAction::back &&
                    prefs.value(setting).toString() == QString::fromUtf8(saved),
                    "Backing out of the rider page saved a nickname edit to disk");
        }
        {
            auto cleared = rider_page();
            const int field = target(cleared, "ID_NET_PLAYER_NAME");
            require(cleared.new_player().name == shortened, "Returning from the picker discarded the live nickname edit");
            for (int i = 0; i < 19; ++i) key(cleared, field, Qt::Key_Backspace);
            require(cleared.choose(target(cleared, "ID_BACK")) == MenuAction::back,
                    "An empty nickname prevented going Back");
        }
        auto reopened = rider_page();
        require(reopened.new_player().name.empty() && reopened.initial_focus() == control(reopened, "ID_NET_PLAYER_NAME") &&
                reopened.choose(control(reopened, "ID_OK")) == MenuAction::update &&
                prefs.value(setting).toString() == QString::fromUtf8(saved),
                "An explicitly cleared draft was replaced, transferred or saved");
    };
    check_draft(true, host_name, saved_host, "ÄccentedÿFormerNam");
    check_draft(false, guest_name, "Visitor", "Visito");
    {
        RaceMenu existing(game, root, font, sprites, strings, host.sequence(), false);
        require(next(existing) == MenuAction::page && next(existing) == MenuAction::page &&
                next(existing) == MenuAction::play, "Saved nickname no longer advances through setup");
        NetworkOptions selection;
        selection.host = true;
        existing.network_choices(selection);
        require(selection.rider.name == saved_host, "Saved nickname was normalized or replaced by the solo name");
    }
    {
        RaceMenu stopped(game, root, font, sprites, strings, host.sequence(), false);
        require(next(stopped) == MenuAction::page && next(stopped) == MenuAction::page &&
                stopped.choose(target(stopped, "ID_STOP_SEQUENCE")) == MenuAction::stop && !host.polling(),
                "Host track Stop did not cancel before opening a room");
    }
    constexpr auto host_rider_name = "Äsa Åke  ";
    constexpr auto guest_rider_name = "MiaÖström";
    std::array<Racer, 2> selected_riders;
    const auto setup = [&](NetworkFlow& flow, bool master, bool duplicate) {
        require(choose(flow, "ID_OK") == Action::select, "Missing network rider page");
        RaceMenu menu(game, root, font, sprites, strings, flow.sequence(), false, {}, &flow.player_name_draft());
        const auto* name_key = master ? host_name : guest_name;
        const auto* other_key = master ? guest_name : host_name;
        const auto saved = prefs.value(name_key);
        const auto other_saved = prefs.value(other_key);
        const int field = target(menu, "ID_NET_PLAYER_NAME");
        const int forward = target(menu, "ID_OK");
        require(menu.initial_focus() == forward && key(menu, forward, Qt::Key_X, "x") == KeyAction::pass &&
                menu.new_player().name == saved.toString().toStdString(),
                "An unfocused name field intercepted a menu key or opened with the wrong name");
        require(key(menu, field, Qt::Key_Right) == KeyAction::typed_and_pass && menu.navigate(field, 1, 0) != field,
                "Directional input got trapped in the network name field");
        for (int i = 0; i < 19; ++i) key(menu, field, Qt::Key_Backspace);
        const auto forward_center = menu.focus_bounds(forward).center();
        require(menu.new_player().name.empty() && menu.hit(forward_center) != forward &&
                menu.choose(forward) == MenuAction::update && menu.initial_focus() == field,
                "An empty network name was replaced or allowed to transfer");
        require(key(menu, field, Qt::Key_Space, " ") == KeyAction::typed && menu.new_player().name == " " &&
                menu.hit(forward_center) != forward, "A space-only name was normalized or allowed to transfer");
        key(menu, field, Qt::Key_Backspace);
        require(key(menu, field, Qt::Key_Escape) == KeyAction::typed &&
                key(menu, field, Qt::Key_Return, "\r") == KeyAction::typed &&
                key(menu, field, Qt::Key_Tab, "\t") == KeyAction::typed &&
                key(menu, field, Qt::Key_unknown, QStringLiteral("é€")) == KeyAction::typed &&
                menu.new_player().name.empty(),
                "Control keys escaped the focused field, or the original editor accepted an unsupported byte");
        require(key(menu, field, Qt::Key_unknown, "A,") == KeyAction::typed && menu.new_player().name == "A," &&
                menu.choose(forward) == MenuAction::update,
                "The editor silently made a wire-invalid name valid");
        key(menu, field, Qt::Key_Backspace);
        key(menu, field, Qt::Key_Backspace);
        const QString name = QString::fromUtf8(master || duplicate ? host_rider_name : guest_rider_name);
        require(key(menu, field, Qt::Key_unknown, name) == KeyAction::typed &&
                key(menu, field, Qt::Key_X, "x") == KeyAction::typed &&
                menu.new_player().name == name.toStdString(),
                "Nine original editor bytes did not fit exactly, or a tenth character was accepted");
        const auto initial = menu.new_player();
        menu.choose(target(menu, "Character_Next"));
        require(next(menu) == MenuAction::page && menu.choose(target(menu, "ID_BACK")) == MenuAction::page &&
                menu.new_player().name == name.toStdString() && next(menu) == MenuAction::page,
                "Board Back lost the edited network nickname or changed the sequence");
        menu.choose(target(menu, "Board_Next"));
        menu.choose(target(menu, master ? "ID_STANCE_SELECTION_GOOFY" : "ID_STANCE_SELECTION_REGULAR"));
        const auto rider = menu.new_player();
        require(rider.character != initial.character && rider.board != initial.board && rider.goofy == master,
                "Authored controls did not change the character, board or stance");
        selected_riders[master ? 0 : 1] = {name.toStdString(), rider.character, rider.board, master};
        if (master) {
            require(next(menu) == MenuAction::page, "Host board confirmation skipped course selection");
            menu.choose(target(menu, "ID_ENVIRONMENT_SELECTION_ENVIRONMENT_3"));
            menu.choose(target(menu, "ID_TRACK_SELECTION_TRACK_1"));
            menu.choose(target(menu, "ID_DAYTIME_SELECTION_CLOUDY"));
        }
        require(prefs.value(name_key) == saved, "Browsing rider setup saved a nickname early");
        require(next(menu) == MenuAction::play && flow.connect_rider(menu) == Action::page, "Lobby not reached");
        require(prefs.value(name_key).toString() == name && prefs.value(other_key) == other_saved &&
                prefs.value(solo_name).toString() == "SoloRider",
                "Finishing rider setup lost the entered name or changed another profile");
    };
    endpoint(host, 0);
    endpoint(host, 0, true);
    setup(host, true, false);
    const auto& lobby = host.session().lobby();
    require(lobby.revision != 0 && lobby.rules.rounds == 1 && lobby.rules.weather == "cloudy" &&
                lobby.seats.front().rider == selected_riders.front(),
            "Original-menu room did not use manual rounds or lost the host's selected rider");
    endpoint(guest, host.session().port(), false, "127.0.0.2");
    choose(guest, "search_lan");
    until([&] {
        QApplication::processEvents();
        host.poll();
        guest.poll();
        return !guest.polling();
    });
    require(guest.status().startsWith("No advertised races") && guest.focus_bounds(control(guest, "Game_Next")).isEmpty(),
            "Private host appeared in loopback discovery");
    // Direct join to the same non-default address and automatic port,
    // without configuring the independent LAN search field.
    endpoint(guest, host.session().port());
    setup(guest, false, true);
    try {
        until([&] { host.poll(); guest.poll(); return false; });
    } catch (const NetworkNameReserved& error) {
        guest.disconnected(error);
    }
    require(guest.page().subtitle_id == "ID_LABEL_NETWORK_ERROR_SUB_HEADLINE" && !guest.polling(), "Missing name rejection");
    control(guest, "TEXT_ID_NETWORK_NAME_RESERVED");
    require(choose(guest, "ID_BACK") == Action::page, "Name rejection did not return to setup for retry");
    setup(guest, false, false);
    constexpr auto start = "ID_MULTIPLAYER_NETWORK_RACE_SEND_FORCE_START_GAME";
    constexpr auto ready = "ID_NETWORK_READY";
    choose(host, ready);
    require(host.focus_bounds(control(host, start)).isEmpty(), "Host can start alone");
    until([&] { host.poll(); guest.poll(); return !guest.session().lobby().seats.empty(); });
    for (auto* flow : {&host, &guest}) {
        const auto& seats = flow->session().lobby().seats;
        require(seats.size() == selected_riders.size() && seats[0].rider == selected_riders[0] &&
                    seats[1].rider == selected_riders[1],
                "Waiting room confirmation changed a peer's exact name, character, board or stance");
    }
    choose(guest, ready);
    require(guest.focus_bounds(control(guest, ready)).isEmpty(), "Guest enabled before ready echo");
    until([&] { host.poll(); guest.poll(); return host.session().can_start() && !guest.focus_bounds(control(guest, ready)).isEmpty(); });
    target(host, start);
    choose(guest, ready);
    until([&] {
        host.poll();
        guest.poll();
        return host.focus_bounds(control(host, start)).isEmpty() && !guest.focus_bounds(control(guest, ready)).isEmpty();
    });

    // Let the host see Ready, but don't let the guest receive its echo before Stop.
    choose(guest, ready);
    until([&] { host.poll(); return host.session().can_start(); });
    const int stale_start = target(host, start);
    require(guest.focus_bounds(control(guest, ready)).isEmpty() &&
            choose(guest, "ID_STOP_SEQUENCE") == Action::back && !guest.polling(),
            "Guest Stop while Ready was pending did not return to the parent");
    require(host.choose(nullptr, stale_start) != Action::race &&
            host.focus_bounds(control(host, start)).isEmpty() && host.session().lobby().seats.size() == 1,
            "Stale Start handed off after the only guest left");

    setup(guest, false, false);
    until([&] { host.poll(); guest.poll(); return !guest.session().lobby().seats.empty(); });
    require(!guest.session().lobby().seats.at(1).ready && !guest.focus_bounds(control(guest, ready)).isEmpty(),
            "Rejoining after pending Ready did not restore the unready control");
    choose(guest, ready);
    {
        const auto port = host.session().port();
        require(choose(host, "ID_BACK") == Action::select_course && host.session().port() == port &&
                    host.session().lobby().seats.size() == 2,
                "Host waiting-room Back disconnected the guest instead of reopening the course page");
        RaceMenu picker(game, root, font, sprites, strings, host.sequence(), false);
        picker.select_network_course(host.session().lobby().rules);
        require(picker.choose(target(picker, "ID_STOP_SEQUENCE")) == MenuAction::stop &&
                    host.stop() == Action::back && !host.polling(),
                "Host course Stop did not close the waiting room and end the sequence");
    }
    try {
        until([&] { guest.poll(); return false; });
    } catch (const std::runtime_error& error) {
        guest.disconnected(error);
    }
    control(guest, "TEXT_ID_NETWORK_DISCONNECTED");
    require(!guest.polling() && choose(guest, "ID_BACK") == Action::back,
            "Host loss with Ready pending did not return the guest to the parent");
    const auto room_poll = [&] {
        require(host.poll() != Action::race && guest.poll() != Action::race,
                "Live room started a round without the host pressing Start");
    };
    const auto join_room = [&] {
        setup(host, true, false);
        endpoint(guest, host.session().port());
        setup(guest, false, false);
        until([&] { room_poll(); return guest.session().lobby().seats.size() == 2; });
    };
    const auto start_race = [&] {
        choose(host, ready);
        choose(guest, ready);
        until([&] {
            room_poll();
            return host.session().can_start() && !guest.focus_bounds(control(guest, ready)).isEmpty();
        });
        require(choose(host, start) == Action::race, "Ready host could not hand off to loading");
        until([&] { return guest.poll() == Action::race; });
    };
    for (const bool host_quits : {false, true}) {
        join_room();
        start_race();
        auto& quitter = host_quits ? host : guest;
        auto& peer = host_quits ? guest : host;
        peer.session().loaded(123);
        require(!peer.session().racing(), "Countdown before the other rider loaded");
        require(quitter.finish({{"aborted", true}}) == Action::back && !quitter.polling(),
                "Quitting during load did not stop the local sequence");
        try {
            until([&] {
                require(!peer.session().racing(), "A departed rider released the countdown");
                return false;
            }, "Peer did not observe a departure during load");
        } catch (const std::runtime_error& error) {
            peer.disconnected(error);
        }
        control(peer, "TEXT_ID_NETWORK_DISCONNECTED");
        require(!peer.polling() && choose(peer, "ID_BACK") == Action::back,
                "Peer disconnection did not return to the network parent after dismissal");
    }
    join_room();
    // Scheduled sessions still negotiate and advance their separate two-round series.
    check_pause_recording(game, host.session().lobby(), work);

    QImage captures;
    if (capture) {
        captures = QImage(2048, 1536, QImage::Format_RGB32);
        captures.fill(QColor(11, 24, 35));
    }
    const auto capture_panel = [&](const auto& panel, int col, int row) {
        if (!capture) return;
        QPainter painter(&captures);
        painter.translate(col * 1024, row * 768);
        painter.setClipRect(0, 0, 1024, 768);
        font.draw(painter, {110, 20}, panel.page().title, 1, 820);
        font.draw(painter, {110, 62}, panel.page().subtitle, 1, 820);
        panel.draw(painter, panel.initial_focus(), 0, true);
    };

    constexpr auto totals = "ID_MULTIPLAYER_NETWORK_RACE_TOTAL_RESULTS";
    constexpr auto review = "ID_MULTIPLAYER_NETWORK_RACE_RESULTS";
    constexpr auto village = "data/levels/village/tracks/easy/resource_config.txt";
    constexpr auto forest = "data/levels/forest/tracks/easy/resource_config.txt";
    const auto port = host.session().port();
    const auto wait_for_room = [&](unsigned revision) {
        until([&] {
            room_poll();
            return guest.session().lobby().revision == revision && guest.session().lobby().seats.size() == 2;
        }, "Guest did not receive the updated live room");
    };
    const auto check_room = [&](unsigned completed, unsigned host_points, unsigned guest_points) {
        require(host.session().port() == port && host.session().lobby().seats == guest.session().lobby().seats,
                "The listener or shared seats changed between rounds");
        for (auto* flow : {&host, &guest}) {
            const auto& room = flow->session().lobby();
            require(room.completed_rounds == completed && room.rules.rounds == 1 &&
                        room.seats.at(0).rider == selected_riders[0] && room.seats.at(0).points == host_points &&
                        room.seats.at(1).rider == selected_riders[1] && room.seats.at(1).points == guest_points &&
                        !room.seats.at(0).ready && !room.seats.at(1).ready && !flow->session().racing(),
                    "Live room lost a rider or a score, retained Ready, or started itself");
        }
        require(!host.session().can_start(), "Host Start did not require new ready signals");
    };
    const auto complete_round = [&](unsigned winner, unsigned host_points, unsigned guest_points) {
        const auto revision = host.session().lobby().revision;
        auto result = finish_short_round(root, work, host.session(), guest.session(), winner);
        const auto& riders = result.report.at("rounds").at(0).at("field").at("riders");
        require(riders.at(0).at("lane") == winner && riders.at(0).at("points") == 10 &&
                    riders.at(1).at("lane") == 1 - winner && riders.at(1).at("points") == 6 &&
                    result.totals.at(0) == host_points && result.totals.at(1) == guest_points,
                "Reversed finishes did not award 10/6, then give the riders tied cumulative scores");
        // Send actual committed field results to the menu only after both
        // protocol confirmations and both explicit room transitions.
        for (auto* flow : {&guest, &host}) {
            result.report["local_lane"] = flow->session().lobby().local_lane;
            flow->session().return_to_lobby(result.totals);
            require(flow->finish(result.report) == Action::page && flow->page().subtitle_id == totals && flow->polling(),
                    "Confirmed results did not keep the live room connected");
        }
        wait_for_room(revision + 1);
        check_room(winner + 1, host_points, guest_points);
        capture_panel(host, int(winner), 0);
        return std::move(result.report);
    };

    start_race();
    complete_round(0, 10, 6);
    require(choose(host, "ID_OK") == Action::page && host.focus_bounds(control(host, start)).isEmpty(),
            "Totals OK did not return to the original unready room");
    capture_panel(host, 0, 1);
    choose(host, ready);
    until([&] {
        room_poll();
        require(guest.page().subtitle_id == totals, "Polling changed the active results page");
        return guest.session().lobby().seats.at(0).ready;
    }, "Guest results stopped pumping the live room");
    require(choose(guest, "ID_BACK") == Action::page && guest.page().subtitle_id == review &&
                choose(guest, "ID_OK") == Action::page && guest.page().subtitle_id == totals &&
                choose(guest, "ID_OK") == Action::page, "Review did not return through totals to the original room");
    target(guest, ready);

    const auto open_course = [&] {
        require(choose(host, "ID_BACK") == Action::select_course, "Host Back did not open the in-room course picker");
    };
    const auto revision = host.session().lobby().revision;
    {
        const auto seats = host.session().lobby().seats;
        require(host.back() == Action::select_course, "Keyboard Back disconnected the host");
        RaceMenu picker(game, root, font, sprites, strings, host.sequence(), false);
        picker.select_network_course(host.session().lobby().rules);
        require(next(picker) == MenuAction::play && host.connect_rider(picker) == Action::page &&
                    host.session().port() == port && host.session().lobby().revision == revision &&
                    host.session().lobby().rules.course == village && host.session().lobby().seats == seats,
                "Confirming the existing course changed the room, rules or readiness");
    }
    {
        open_course();
        RaceMenu picker(game, root, font, sprites, strings, host.sequence(), false);
        picker.select_network_course(host.session().lobby().rules);
        picker.choose(target(picker, "ID_ENVIRONMENT_SELECTION_ENVIRONMENT_2"));
        picker.choose(target(picker, "ID_DAYTIME_SELECTION_DAY"));
        capture_panel(picker, 1, 1);
        require(next(picker) == RaceMenu::Action::play && host.connect_rider(picker) == Action::page &&
                    host.session().lobby().revision == revision + 1,
                "Host Course did not update the existing room");
    }
    // Deliver a real Ready based on the old room snapshot after the host
    // changed revisions but before the guest has polled that update.
    require(guest.session().lobby().revision == revision, "Guest no longer has the stale Ready snapshot");
    choose(guest, ready);
    require(guest.focus_bounds(control(guest, ready)).isEmpty(), "Ready did not wait for an echo");
    require(!host.session().poll_lobby(), "A stale Ready left the lobby phase");
    wait_for_room(revision + 1);
    check_room(1, 10, 6);
    target(guest, ready);
    require(guest.session().lobby().rules.course == forest && guest.session().lobby().rules.weather == "day",
            "The guest did not receive the selected course and weather");

    {
        open_course();
        RaceMenu picker(game, root, font, sprites, strings, host.sequence(), false);
        picker.select_network_course(host.session().lobby().rules);
        // Change only the environment back to the short-grid course. This
        // also checks that the picker inherited the room's weather.
        picker.choose(target(picker, "ID_ENVIRONMENT_SELECTION_ENVIRONMENT_3"));
        require(next(picker) == RaceMenu::Action::play && host.connect_rider(picker) == Action::page,
                "Host could not choose the next round's course");
    }
    wait_for_room(revision + 2);
    check_room(1, 10, 6);
    require(guest.session().lobby().rules.course == village && guest.session().lobby().rules.weather == "day",
            "Reopening Course inherited stale course or weather choices");
    const auto paint = [](const auto& panel) {
        QImage image(1024, 768, QImage::Format_RGB32);
        image.fill(QColor(11, 24, 35));
        {
            QPainter painter(&image);
            panel.draw(painter, panel.initial_focus(), 0, true);
        }
        return image;
    };

    start_race();
    auto remaining = complete_round(1, 16, 16);
    {
        // Exercise the guest-side seam with a completed field whose middle
        // seat vanished before the authoritative two-seat snapshot arrived.
        auto starting = remaining;
        auto& riders = starting.at("rounds").at(0).at("field").at("riders");
        riders.at(0)["lane"] = 2;
        auto departed = riders.at(1);
        departed["lane"] = 1;
        departed["name"] = "Departed";
        departed["place"] = 3;
        departed["points"] = 4;
        riders.push_back(std::move(departed));
        auto& standings = starting.at("standings");
        standings.at(1)["lane"] = 2;
        standings.push_back({{"lane", 1}, {"name", "Departed"}, {"points", 4}});
        NetworkSummary compacted(game, font, sprites, strings, starting, 2);
        NetworkSummary expected_guest(game, font, sprites, strings, remaining, 1);
        compacted.refresh_roster({}); // The guest temporarily has no post-race roster.
        const auto& room = guest.session().lobby();
        require(room.local_lane == 1 && compacted.refresh_roster(room) && paint(compacted) == paint(expected_guest),
                "The compacted guest lane picked the old seat rather than preserving the local score and highlight");
        compacted.back();
        expected_guest.back();
        require(paint(compacted) == paint(expected_guest), "Review did not preserve the compacted guest's confirmed finish");
    }
    // The guest was still present in the final committed field, but left while
    // the host was looking at the results. Refresh those pages, not the report.
    require(choose(guest, "ID_OK") == Action::page && choose(guest, "ID_STOP_SEQUENCE") == Action::back,
            "The guest could not leave the room after round two");
    auto& round_riders = remaining.at("rounds").at(0).at("field").at("riders");
    round_riders.erase(round_riders.begin()); // Guest won; host keeps the second-place award.
    remaining.at("standings").erase(1);       // Tied totals keep the original host first.
    NetworkSummary expected(game, font, sprites, strings, remaining, 0);
    until([&] {
        const auto action = host.poll();
        if (host.session().lobby().seats.size() != 1) return false;
        require(action == Action::update && host.page().subtitle_id == totals && paint(host) == paint(expected),
                "The totals kept a departed guest or stopped showing the host's confirmed awards");
        return true;
    }, "The room did not observe the guest's departure on the totals page");
    expected.back();
    require(choose(host, "ID_BACK") == Action::page && host.page().subtitle_id == review && paint(host) == paint(expected),
            "The round detail did not drop the departed winner and compact the displayed place");
    require(choose(host, "ID_OK") == Action::page && choose(host, "ID_OK") == Action::page && host.stop() == Action::back,
            "The host could not leave the live room after reviewing round two");
    if (capture) {
        QFile target(QFile::decodeName(capture));
        require(target.open(QIODevice::WriteOnly | QIODevice::NewOnly) && captures.save(&target, "PNG"),
                "Cannot save private network panel capture");
    }
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    QTemporaryDir work;
    if (!work.isValid() || (argc != 2 && argc != 3)) return 1;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, work.path());
    fs::path root = fs::canonical(argv[1]);
    if (!fs::is_directory(root)) {
        root = fs::path(work.path().toStdString()) / "Game";
        import_game(argv[1], root, {});
    }
    check_installation(root, fs::path(work.path().toStdString()), argc == 3 ? argv[2] : nullptr);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
