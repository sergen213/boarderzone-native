#include "network_flow.hpp"
#include "network_picker.hpp"
#include "race_menu.hpp"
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
#include <iostream>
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
void until(auto complete) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!complete()) {
        if (std::chrono::steady_clock::now() >= deadline) throw std::logic_error("Lobby stalled");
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
void check_installation(const fs::path& root) {
    Installation game(root);
    const auto strings = menu_strings(game);
    MenuSprites sprites;
    MenuFont font(game, {});
    NetworkOptions direct;
    NetworkPicker list(game, font, sprites, strings, direct);
    std::vector<ListedRace> races;
    for (int i = 0; i < 16; ++i)
        races.push_back({"127.0.0.1", std::uint16_t(30000 + i), "Zoëÿ", "data/levels/village/tracks/easy/resource_config.txt", 1, 2});
    list.discovered(std::move(races));
    const auto pick = [&](const char* id) { return list.choose(target(list, id), direct); };
    pick("Game_Prev");
    require(direct.port == default_race_port, "Browsing connected to a server");
    pick("ID_OK");
    require(direct.port == 30015, "Last advertised game not selectable");
    const auto plate = list.focus_bounds(control(list, "Game_List"));
    list.choose(list.hit(plate.topLeft() + QPointF(20, 16)), direct);
    pick("ID_OK");
    require(direct.port == 30012, "Second-page click selected a game from page one");
    list.discovered({});
    pick("ID_OK");
    require(direct.port == default_race_port, "Direct entry inherited a stale advertised port");

    NetworkFlow host(game, font, sprites, strings, true), guest(game, font, sprites, strings, false);
    const auto choose = [](auto& flow, const char* id) { return flow.choose(nullptr, target(flow, id)); };
    const auto setup = [&](NetworkFlow& flow, bool master, bool duplicate) {
        require(choose(flow, "ID_OK") == Action::select, "Missing network rider page");
        RaceMenu menu(game, root, font, sprites, strings, flow.sequence(), false);
        const auto next = [&] { return menu.choose(target(menu, "ID_OK")); };
        menu.choose(target(menu, "ID_NET_PLAYER_NAME"));
        QKeyEvent erase(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
        for (int i = 0; i < 19; ++i) menu.edit(erase);
        require(menu.choose(control(menu, "ID_OK")) == RaceMenu::Action::update, "Accepted empty network name");
        QKeyEvent text(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, master || duplicate ? "Andréÿ" : "Mia");
        require(menu.edit(text) == RaceMenu::KeyAction::typed, "Latin-1 name not editable");
        require(next() == RaceMenu::Action::page && menu.back() == RaceMenu::Action::page && next() == RaceMenu::Action::page,
                "Board Back lost the network sequence");
        menu.choose(target(menu, "ID_STANCE_SELECTION_GOOFY"));
        if (master) {
            require(next() == RaceMenu::Action::page && menu.back() == RaceMenu::Action::stop, "Host track Back did not cancel");
            menu.choose(target(menu, "ID_DAYTIME_SELECTION_CLOUDY"));
        }
        require(next() == RaceMenu::Action::play && flow.connect_rider(menu) == Action::page, "Lobby not reached");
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
    guest.back();
    setup(guest, false, false);
    constexpr auto start = "ID_MULTIPLAYER_NETWORK_RACE_SEND_FORCE_START_GAME";
    constexpr auto ready = "ID_NETWORK_READY";
    choose(host, ready);
    require(host.focus_bounds(control(host, start)).isEmpty(), "Host can start alone");
    until([&] { host.poll(); guest.poll(); return !guest.session().lobby().seats.empty(); });
    require(guest.session().lobby().seats.front().rider.name == "Andréÿ", "Remote name changed");
    choose(guest, ready);
    require(guest.focus_bounds(control(guest, ready)).isEmpty(), "Guest enabled before ready echo");
    until([&] { host.poll(); guest.poll(); return host.session().can_start() && !guest.focus_bounds(control(guest, ready)).isEmpty(); });
    target(host, start);
    choose(guest, ready);
    until([&] { host.poll(); guest.poll(); return host.focus_bounds(control(host, start)).isEmpty(); });
    host.back();
    try {
        until([&] { guest.poll(); return false; });
    } catch (const std::runtime_error& error) {
        guest.disconnected(error);
    }
    control(guest, "TEXT_ID_NETWORK_DISCONNECTED");
    require(!guest.polling() && choose(guest, "ID_BACK") == Action::page, "Broken connection retained a session");
    setup(host, true, false);
    endpoint(guest, host.session().port());
    setup(guest, false, false);
    choose(host, ready);
    until([&] { host.poll(); guest.poll(); return !guest.session().lobby().seats.empty(); });
    choose(guest, ready);
    until([&] { host.poll(); guest.poll(); return host.session().can_start(); });
    require(choose(host, start) == Action::race, "Ready host could not hand off to loading");
    until([&] { return guest.poll() == Action::race; });
    // Stop at the real Load packet; this test never enters a ride.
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
    check_installation(root);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
