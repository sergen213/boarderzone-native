#include "network_wait.hpp"
#include "menu_keys.hpp"
#include <algorithm>
#include <stdexcept>

namespace boarder {
namespace {
int control(const MenuSelectionPage& page, std::string_view id, std::string_view kind) {
    const auto it = std::ranges::find(page.controls, id, &MenuSelectionControl::id);
    if (it == page.controls.end() || it->kind != kind)
        throw std::runtime_error("Missing network lobby control: " + std::string(id));
    return int(it - page.controls.begin());
}

QPointF position(const MenuSelectionControl& c) { return {c.position.x, c.position.y}; }
constexpr std::string_view disconnect = "Esc: Disconnect";
} // namespace

NetworkWait::NetworkWait(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
                         const NetworkOptions& setup)
    : font_(font), sprites_(sprites),
      page_(menu_selection_page(game, strings, setup.host ? "ID_FUNCTION_NETWORK_RACE_MASTER_WAIT_FOR_GAME"
                                                          : "ID_FUNCTION_NETWORK_RACE_WAIT_FOR_GAME")),
      joined_(control(page_, "Joined_Players", "Menu_Selection_List")),
      results_(control(page_, "Results", "Menu_Results_Shower")),
      back_(control(page_, setup.host ? "ID_BACK" : "ID_STOP_SEQUENCE", "Menu_Button")),
      start_(setup.host ? control(page_, "ID_MULTIPLAYER_NETWORK_RACE_SEND_FORCE_START_GAME", "Menu_Button") : -1),
      ready_(int(page_.controls.size())), players_(game, page_.controls[joined_], sprites), address_(setup.address) {
    if (page_.controls[joined_].item_type != "Joined Net Player")
        throw std::runtime_error("Expected joined network players");
    if (page_.background_template.empty()) page_.background_template = "mainmenu_black";
    page_.controls[back_].label.clear(); // Back_Button carries its own arrow in both layouts.
    auto& ready = page_.controls.emplace_back();
    ready.kind = "Menu_Button";
    ready.id = "ID_NETWORK_READY";
    ready.mesh = setup.host ? "command_button" : "item_button";
    ready.label = "Ready";
    font.include(page_.title);
    font.include(page_.subtitle);
    if (!setup.host) font.include(disconnect);
    font.include("Connecting...");
    font.include("Not Ready");
    font.include("Sending...");
    for (const auto& c : page_.controls) {
        font.include(c.label);
        if (!sprites.contains(c.mesh)) load_menu_sprites(sprites, game, c.mesh);
        if (!sprites.contains(c.mesh) || (c.kind == "Menu_Button" && c.id != "ID_DUMMY" &&
                                          !sprites.contains(c.mesh + "_focus")))
            throw std::runtime_error("Missing network lobby artwork: " + c.mesh);
    }
    // Both installed rooms have space to the left of Back.
    const auto& back = page_.controls[back_];
    const auto center = sprites.at(back.mesh).bounds(position(back)).center();
    const auto offset = sprites.at(ready.mesh).bounds({});
    const auto left = page_.controls[setup.host ? start_ : joined_].position.x;
    ready.position = {float(left - offset.left()), float(center.y() - offset.center().y())};
    refresh({}, setup.port, false, false);
}

bool NetworkWait::refresh(const LobbyState& state, std::uint16_t port, bool can_start, bool ready_pending) {
    const bool joined = !state.seats.empty();
    const int local = joined ? int(state.local_lane) : -1;
    const bool live = state.revision != 0;
    const bool same_seats = local == local_ && state.seats == seats_;
    const bool same_rules = live == live_ && state.rules == race_;
    const bool same_count = state.seats.size() == seats_.size();
    const bool ready_enabled = joined && !ready_pending;
    const bool start_enabled = start_ >= 0 && ready_enabled && can_start;
    if (endpoint_.empty() || port_ != port) {
        port_ = port;
        endpoint_ = (address_.contains(':') ? '[' + address_ + ']' : address_) + ':' + std::to_string(port);
        font_.include(endpoint_);
    } else if (same_seats && same_rules && can_ready_ == ready_enabled && can_start_ == start_enabled) {
        return false;
    }
    can_ready_ = ready_enabled;
    can_start_ = start_enabled;
    page_.controls[ready_].label = ready_pending ? "Sending..." :
        joined && state.seats.at(local).ready ? "Not Ready" : "Ready";
    if (!same_seats || live != live_) {
        local_ = local;
        seats_ = state.seats;
        players_.select(local_, int(seats_.size()));
        names_.clear();
        status_.clear();
        for (int i = 0; i < int(seats_.size()); ++i) {
            const auto& seat = seats_[i];
            names_.push_back(QString::fromStdString(seat.rider.name).toLatin1().toStdString());
            auto& line = status_.emplace_back(seat.ready ? "Ready" : "Waiting");
            if (live) line += "  " + std::to_string(seat.points) + " pts";
            if (i == 0) line += "  Host";
            if (i == local_) line += "  You";
            font_.include(names_.back());
            font_.include(line);
        }
    }
    live_ = live;
    if (!same_rules) race_ = state.rules;
    if (joined && (!same_rules || !same_count)) {
        const auto path = QString::fromStdString(race_.course);
        course_ = path.section('/', 2, 2).toStdString() + " / " + path.section('/', -2, -2).toStdString() +
                  "    Weather: " + race_.weather;
        rules_ = "Riders: " + std::to_string(seats_.size()) + '/' + std::to_string(race_.capacity);
        if (!live_) rules_ += "    Rounds: " + std::to_string(race_.rounds);
        rules_ += "    Limit: " + std::to_string(race_.ticks / 100);
        if (race_.ticks % 100) rules_ += '.' + std::to_string(100 + race_.ticks % 100).substr(1);
        rules_ += 's';
        font_.include(course_);
        font_.include(rules_);
    }
    return true;
}

bool NetworkWait::enabled(int index) const {
    return index == back_ || (index == ready_ && can_ready_) || (index == start_ && can_start_);
}

NetworkWait::Action NetworkWait::choose(int index) const {
    if (!enabled(index)) throw std::logic_error("Inactive network lobby button");
    if (index == back_) return Action::back;
    return index == ready_ ? Action::ready : Action::start;
}

QRectF NetworkWait::focus_bounds(int index) const {
    if (!enabled(index)) return {};
    const auto& c = page_.controls[index];
    return sprites_.at(c.mesh).bounds(position(c));
}

int NetworkWait::hit(QPointF point) const {
    for (int i = int(page_.controls.size()) - 1; i >= 0; --i)
        if (focus_bounds(i).contains(point)) return i;
    return -1;
}

int NetworkWait::navigate(int from, int dx, int dy) const {
    if (!enabled(from)) return initial_focus();
    return menu_neighbor(from, dx, dy, int(page_.controls.size()), [&](int i) { return focus_bounds(i); });
}

void NetworkWait::draw(QPainter& painter, int focus, double, bool) const {
    const auto& results = page_.controls[results_];
    const auto first = position(page_.controls[joined_]);
    const auto column = position(results);
    const auto& plate = sprites_.at(results.mesh);
    plate.draw(painter, column);
    players_.draw(painter, font_, names_, false);
    const auto right = plate.bounds(column).right();
    // Align readiness with Joined_Players, not the drifting score columns.
    const auto step = 32 * (1 + page_.controls[joined_].line_gap.y);
    for (int i = 0; i < int(status_.size()); ++i)
        font_.draw(painter, {column.x(), first.y() + i * step}, status_[i], 1, right - column.x(), i == local_);
    // Follow the slant of the two plates at the bottom of the roster.
    const auto details = [&](int y, std::string_view text) {
        const auto pos = first + QPointF(y * .125, y);
        font_.draw(painter, pos, text, 1, right - pos.x());
    };
    if (names_.empty()) details(0, "Connecting...");
    else {
        details(280, course_);
        details(316, rules_);
    }
    details(352, endpoint_);
    for (int i = 0; i < int(page_.controls.size()); ++i) {
        const auto& c = page_.controls[i];
        if (c.kind != "Menu_Button") continue;
        const bool dim = !enabled(i) && c.id != "ID_DUMMY";
        if (dim) {
            painter.save();
            painter.setOpacity(.38);
        }
        const auto& sprite = sprites_.at(enabled(i) && i == focus ? c.mesh + "_focus" : c.mesh);
        const auto rect = sprite.bounds(position(c));
        sprite.draw(painter, position(c));
        if (!c.label.empty()) {
            const float scale = i == start_ ? 1.5f : 1.15f;
            const auto start = rect.topLeft() + QPointF(20, (rect.height() - 32 * scale) * .5);
            font_.draw(painter, start, c.label, scale, rect.width() - 38);
        }
        if (dim) painter.restore();
    }
    if (start_ < 0) {
        const auto& ready = page_.controls[ready_];
        const auto area = sprites_.at(ready.mesh).bounds(position(ready));
        font_.draw(painter, area.bottomLeft() + QPointF(20, 2), disconnect, .8f, area.width() - 40);
    }
}
} // namespace boarder
