#include "network_field.hpp"
#include "network_flow.hpp"
#include "network_picker.hpp"
#include "race_menu.hpp"
#include "ride_script.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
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
void endpoint(NetworkFlow& flow, int port, bool cancel = false) {
    // Always edit on the real modal dialog. No public listener or LAN search.
    bool rejected = false, private_access = false;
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
        address->setText("127.0.0.1");
        for (auto* field : editor->findChildren<QLineEdit*>())
            if (field->accessibleName() == "Discovery IP") field->setText("127.0.0.1");
        for (auto* field : editor->findChildren<QSpinBox*>()) {
            if (field->accessibleName().endsWith("port")) field->setValue(port);
            if (field->accessibleName() == "Rounds") field->setValue(cancel ? 1 : 20);
        }
        if (auto* advertise = editor->findChild<QCheckBox*>()) {
            advertise->click(); // Reopening a private host keeps this control disabled.
            for (auto* field : editor->findChildren<QLineEdit*>())
                if (field->accessibleName() == "Private allowlist") field->setText("127.0.0.1");
            private_access = !advertise->isChecked() && !advertise->isEnabled();
        }
        buttons->button(cancel ? QDialogButtonBox::Cancel : QDialogButtonBox::Ok)->click();
        if (editor->isVisible()) buttons->button(QDialogButtonBox::Cancel)->click();
    });
    const auto result = flow.choose(nullptr, target(flow, "connection_settings"));
    require(rejected, "Accepted a nonnumeric connection address");
    require(port || private_access, "Private host still advertises");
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

void check_installation(const fs::path& root, const fs::path& work) {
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
     QSettings prefs("boarderzone-native", "viewer");
     const auto* host_name = "originalMenu/network/hostName";
     const auto* guest_name = "originalMenu/network/guestName";
     const auto* solo_name = "originalMenu/name";
     prefs.setValue(host_name, "HomeNickname");
     prefs.setValue(guest_name, "Visitor");
     prefs.setValue(solo_name, "SoloRider");
     {
         RaceMenu existing(game, root, font, sprites, strings, host.sequence(), false);
         require(next(existing) == RaceMenu::Action::page && next(existing) == RaceMenu::Action::page &&
                 next(existing) == RaceMenu::Action::play, "Saved nickname no longer advances through setup");
         NetworkOptions selection;
         selection.host = true;
         existing.network_choices(selection);
         require(selection.rider.name == "HomeNickname", "Saved nickname was truncated or replaced by the solo name");
     }
     {
         RaceMenu cancelled(game, root, font, sprites, strings, host.sequence(), false);
         cancelled.choose(target(cancelled, "ID_NET_PLAYER_NAME"));
         QKeyEvent erase(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
         QKeyEvent append(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, "x");
         require(cancelled.edit(erase) == RaceMenu::KeyAction::typed &&
                 cancelled.edit(append) == RaceMenu::KeyAction::update,
                 "Long saved nickname could not be shortened or allowed more input");
         require(cancelled.choose(target(cancelled, "ID_BACK")) == RaceMenu::Action::back &&
                 prefs.value(host_name).toString() == "HomeNickname",
                 "Backing out of the rider page saved a nickname edit");
     }
     const auto setup = [&](NetworkFlow& flow, bool master, bool duplicate) {
         require(choose(flow, "ID_OK") == Action::select, "Missing network rider page");
         RaceMenu menu(game, root, font, sprites, strings, flow.sequence(), false);
         const auto* name_key = master ? host_name : guest_name;
         const auto* other_key = master ? guest_name : host_name;
         const auto saved = prefs.value(name_key);
         const auto other_saved = prefs.value(other_key);
         menu.choose(target(menu, "ID_NET_PLAYER_NAME"));
         QKeyEvent erase(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
         for (int i = 0; i < 19; ++i) menu.edit(erase);
         require(menu.choose(control(menu, "ID_OK")) == RaceMenu::Action::update, "Accepted empty network name");
         const QString name = master || duplicate ? "AndréÿÅke" : "MiaÄström";
         QKeyEvent text(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, name);
         require(menu.edit(text) == RaceMenu::KeyAction::typed, "Nine Latin-1 characters did not fit the network field");
         QKeyEvent append(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, "é");
         require(menu.edit(append) == RaceMenu::KeyAction::update, "Network field accepted a tenth character");
         require(next(menu) == RaceMenu::Action::page && menu.back() == RaceMenu::Action::page &&
                 next(menu) == RaceMenu::Action::page, "Board Back lost the network sequence");
         menu.choose(target(menu, "ID_STANCE_SELECTION_GOOFY"));
         if (master) {
             require(next(menu) == RaceMenu::Action::page && menu.back() == RaceMenu::Action::stop, "Host track Back did not cancel");
             menu.choose(target(menu, "ID_DAYTIME_SELECTION_CLOUDY"));
         }
         require(prefs.value(name_key) == saved, "Browsing rider setup saved a nickname early");
         require(next(menu) == RaceMenu::Action::play && flow.connect_rider(menu) == Action::page, "Lobby not reached");
         require(prefs.value(name_key).toString() == name && prefs.value(other_key) == other_saved &&
                 prefs.value(solo_name).toString() == "SoloRider",
                 "Finishing rider setup lost the entered name or changed another profile");
     };
    endpoint(host, 0);
    endpoint(host, 0, true);
    setup(host, true, false);
    const auto& lobby = host.session().lobby();
    require(lobby.rules.rounds == 20 && lobby.rules.weather == "cloudy" && lobby.seats.front().rider.goofy,
            "Cancelled form, stance or host lighting not respected");
    endpoint(guest, host.session().port());
    choose(guest, "search_lan");
    until([&] {
        QApplication::processEvents();
        host.poll();
        guest.poll();
        return !guest.polling();
    });
    require(guest.status().startsWith("No advertised races") && guest.focus_bounds(control(guest, "Game_Next")).isEmpty(),
            "Private host appeared in loopback discovery");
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
    require(guest.session().lobby().seats.front().rider.name == "AndréÿÅke", "Remote name changed");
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
    require(choose(host, "ID_BACK") == Action::page && !host.polling(), "Host Back did not close the lobby for setup");
    target(host, "connection_settings");
    try {
        until([&] { guest.poll(); return false; });
    } catch (const std::runtime_error& error) {
        guest.disconnected(error);
    }
    control(guest, "TEXT_ID_NETWORK_DISCONNECTED");
    require(!guest.polling() && choose(guest, "ID_BACK") == Action::back,
            "Host loss with Ready pending did not return the guest to the parent");
    setup(host, true, false);
    endpoint(guest, host.session().port());
    setup(guest, false, false);
    choose(host, ready);
    until([&] { host.poll(); guest.poll(); return !guest.session().lobby().seats.empty(); });
    choose(guest, ready);
    until([&] { host.poll(); guest.poll(); return host.session().can_start(); });
    require(choose(host, start) == Action::race, "Ready host could not hand off to loading");
    until([&] { return guest.poll() == Action::race; });
    check_pause_recording(game, host.session().lobby(), work);

    using nlohmann::json;
    auto riders = json::array(), standings = json::array();
    for (const auto& seat : host.session().lobby().seats) {
        const auto lane = riders.size();
        standings.push_back({{"lane", lane}, {"name", seat.rider.name}, {"points", 0}});
        riders.push_back({{"lane", lane}, {"name", seat.rider.name}, {"place", nullptr}, {"points", 0},
                          {"status", "dnf"}, {"disconnected", false}});
    }
    auto rounds = json::array();
    rounds.push_back({{"confirmed", true}, {"field", {{"riders", riders}}}});
    riders.at(1)["disconnected"] = true;
    rounds.push_back({{"confirmed", true}, {"field", {{"riders", std::move(riders)}}}});
    const json report{{"rounds", std::move(rounds)}, {"standings", std::move(standings)}};
    guest.finish(report);
    host.finish(report);
    constexpr auto totals = "ID_MULTIPLAYER_NETWORK_RACE_TOTAL_RESULTS";
    constexpr auto review = "ID_MULTIPLAYER_NETWORK_RACE_RESULTS";
    require(guest.page().subtitle_id == totals && choose(host, "ID_OK") == Action::page,
            "Totals did not open or did not return the host to setup");
    target(host, "connection_settings");
    require(!guest.polling() && guest.poll() == Action::idle &&
            choose(guest, "ID_BACK") == Action::page && guest.page().subtitle_id == review,
            "Review required the peer to stay connected");
    require(choose(guest, "ID_OK") == Action::page && guest.page().subtitle_id == totals &&
            choose(guest, "ID_OK") == Action::page, "Review did not return through totals to setup");
    target(guest, "connection_settings");
    require(choose(guest, "ID_BACK") == Action::back, "Setup did not return to the network parent");
}
} // namespace

int main(int argc, char** argv) try {
    QApplication app(argc, argv);
    QTemporaryDir work;
    if (!work.isValid() || argc != 2) return 1;
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, work.path());
    fs::path root = fs::canonical(argv[1]);
    if (!fs::is_directory(root)) {
        root = fs::path(work.path().toStdString()) / "Game";
        import_game(argv[1], root, {});
    }
    check_installation(root, fs::path(work.path().toStdString()));
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
