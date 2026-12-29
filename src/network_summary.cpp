#include "network_summary.hpp"
#include "legacy_text.hpp"
#include "menu_keys.hpp"
#include "race_messages.hpp"
#include "score_table.hpp"
#include <algorithm>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
namespace {
using nlohmann::json;
constexpr auto race_results = "ID_MULTIPLAYER_NETWORK_RACE_RESULTS";
constexpr auto total_results = "ID_MULTIPLAYER_NETWORK_RACE_TOTAL_RESULTS";

QPointF position(const MenuSelectionControl& c) { return {c.position.x, c.position.y}; }

std::string rider_name(const json& row) {
    std::string_view name = row.at("name").get_ref<const std::string&>();
    std::string label;
    label.reserve(name.size());
    while (!name.empty()) label += char(take_latin1_byte(name));
    return label;
}

std::string finish_time(const json& rider) {
    const bool disconnected = rider.at("disconnected").get<bool>();
    if (rider.at("place").is_null()) return disconnected ? "Disconnected" : "DNF";
    // Network results carry the raw rider clock. Truncate it here, not
    // after the separate hundredth-second score conversion.
    auto time = standings_clock(rider.at("elapsed").get<float>());
    if (disconnected) time += " (DC)";
    return time;
}
} // namespace

NetworkStandings::NetworkStandings(const MenuStrings& strings, const json& report, unsigned local_lane,
                                   std::optional<std::size_t> round) {
    const auto& rounds = report.at("rounds");
    const auto index = round.value_or(rounds.size() - 1);
    const auto& race = rounds.at(index);
    const auto& riders = race.at("field").at("riders");
    subtitle = strings.at(round ? race_results : total_results) + " - " + strings.at("TEXT_ID_RACE") + " ";
    const auto room_round = report.find("room_round");
    const bool live = room_round != report.end();
    if (live)
        subtitle += std::to_string(room_round->get<unsigned>());
    else
        subtitle += std::to_string(index + 1) + "/" + std::to_string(rounds.size());
    // Live results omit departures; historical reports show every recorded
    // lane and its frozen result.
    const auto visible = [live](const json& rider) {
        return !live || !rider.at("disconnected").get<bool>();
    };
    const auto& name = strings.at("TEXT_ID_NAME");
    const auto& time = strings.at("TEXT_ID_TIME");
    const auto& points = strings.at("TEXT_ID_POINTS");
    rows.reserve(riders.size() + 1);
    const auto award = [](const json& rider) { return std::to_string(rider.at("points").get<unsigned>()); };
    const auto append = [&](unsigned lane, std::vector<std::string> cells) {
        if (lane == local_lane) human_row = rows.size();
        lanes_.at(rows.size() - 1) = lane;
        rows.push_back(std::move(cells));
    };
    if (round) {
        // B 459aca / E 45999a number the displayed detail list. Keep the
        // native finish order and actual awards, not the original temporary awards.
        rows.push_back({strings.at("TEXT_ID_POS"), name, time, points});
        for (const auto& rider : riders) {
            if (!visible(rider)) continue;
            const auto& place = rider.at("place");
            append(rider.at("lane").get<unsigned>(),
                   {place.is_null() ? "-" : std::to_string(live ? rows.size() : place.get<unsigned>()),
                    rider_name(rider), finish_time(rider), award(rider)});
        }
        return;
    }

    // B/E 434eaf, 434fd3, 435056, 4353dd: descending score, then render
    // name, time and the two point columns. Join by lane, not rank: the
    // last finish order can differ from the stable tournament standings.
    rows.push_back({name, time, points, strings.at("TEXT_ID_TOTAL")});
    std::array<const json*, max_race_players> by_lane{};
    for (const auto& rider : riders) by_lane.at(rider.at("lane").get<unsigned>()) = &rider;
    for (const auto& row : report.at("standings")) {
        const auto lane = row.at("lane").get<unsigned>();
        const auto* rider = by_lane.at(lane);
        if (rider ? !visible(*rider) : live) continue;
        append(lane, {rider_name(row), rider ? finish_time(*rider) : "-", rider ? award(*rider) : "-",
                      std::to_string(row.at("points").get<unsigned>())});
    }
}

bool NetworkStandings::retain_lanes(unsigned visible, bool detail) {
    std::size_t next = 1, human = 0;
    for (std::size_t i = 1; i < rows.size(); ++i) {
        const auto lane = lanes_[i - 1];
        if (!(visible & (1u << lane))) continue;
        if (i == human_row) human = next;
        if (i != next) {
            rows[next] = std::move(rows[i]);
            lanes_[next - 1] = lane;
            if (detail && rows[next][0] != "-") rows[next][0] = std::to_string(next);
        }
        ++next;
    }
    if (next == rows.size()) return false;
    rows.resize(next);
    human_row = human;
    return true;
}

NetworkSummary::NetworkSummary(const Installation& game, MenuFont& font, MenuSprites& sprites,
                               const MenuStrings& strings, const json& report, unsigned local_lane)
    : font_(font), sprites_(sprites) {
    const auto load = [&](Panel& panel, const char* id) {
        auto& layout = panel.layout;
        layout = menu_selection_page(game, strings, id);
        if (layout.background_template.empty()) layout.background_template = "mainmenu_black";
        layout.title_id = "ID_LABEL_NETWORK_RACE_HEADLINE";
        layout.title = strings.at(layout.title_id);
        layout.subtitle_id = id;
        font.include(layout.title);
        for (int i = 0; i < int(layout.controls.size()); ++i) {
            auto& c = layout.controls[i];
            if (c.kind != "Menu_Button") throw std::runtime_error("Unexpected network result control: " + c.id);
            if (c.id == "ID_OK") panel.ok = i;
            else if (c.id == "ID_BACK") panel.back = i;
            else throw std::runtime_error("Unexpected network result button: " + c.id);
            c.label.clear(); // Both buttons are pictures.
            if (!sprites.contains(c.mesh)) load_menu_sprites(sprites, game, c.mesh);
            if (!sprites.contains(c.mesh) || !sprites.contains(c.mesh + "_focus"))
                throw std::runtime_error("Missing network result artwork: " + c.mesh);
        }
        if (panel.ok < 0 || panel.back < 0) throw std::runtime_error("Missing network result button");
        // The original in-race overlay positions overlap when reused with
        // the full-sized menu sprites. Keep both hit areas on the canvas.
        const auto fit = [&](int index, double right) {
            auto& c = layout.controls[index];
            auto rect = sprites.at(c.mesh).bounds(position(c)).united(sprites.at(c.mesh + "_focus").bounds(position(c)));
            const double dx = std::min(0., right - rect.right());
            c.position.x += float(dx);
            c.position.y += float(std::min(0., 752. - rect.bottom()));
            return rect.left() + dx;
        };
        fit(panel.back, fit(panel.ok, 1008.) - 16.);
    };
    load(total_, total_results);
    load(round_, race_results);
    review_label_ = strings.at("ID_BACK") + ": " + strings.at(race_results);
    font.include(review_label_);

    // The network overlays supply the buttons; the shared in-game page
    // supplies the table. Keep only display data once the report goes away.
    auto overlay = menu_selection_page(game, strings, "ID_IN_GAME_RESULTS");
    table_ = std::move(overlay.controls.front());
    // Unlike the race overlay, the menu has a slanted sidebar.
    table_.position.x = 200;
    if (!table_.mesh.empty() && !sprites.contains(table_.mesh)) load_menu_sprites(sprites, game, table_.mesh);
    const auto& rounds = report.at("rounds");
    const auto count = rounds.size();
    if (report.contains("room_round")) {
        live_names_.emplace();
        for (const auto& rider : rounds.back().at("field").at("riders"))
            live_names_->at(rider.at("lane").get<unsigned>()) = rider.at("name").get_ref<const std::string&>();
    }
    sheets_.reserve(count + 1);
    const auto append = [&](NetworkStandings data) {
        font.include(data.subtitle);
        // Only live pages need their display rows again if the room loses a rider.
        auto rows = live_names_ ? data.rows : std::move(data.rows);
        auto human = data.human_row;
        sheets_.push_back({std::move(data), MenuResults(font, table_, std::move(rows), human)});
    };
    for (std::size_t i = 0; i < count; ++i) append({strings, report, local_lane, i});
    append({strings, report, local_lane});
    select(count);
}

void NetworkSummary::select(std::size_t index) {
    current_ = index;
    (totals() ? total_ : round_).layout.subtitle = sheets_[index].standings.subtitle;
}

bool NetworkSummary::refresh_roster(const LobbyState& lobby) {
    // A guest has no seats until the first authoritative room snapshot.
    if (!live_names_ || lobby.seats.empty()) return false;
    unsigned visible = 0;
    for (std::size_t lane = 0; lane < live_names_->size(); ++lane) {
        const auto& name = (*live_names_)[lane];
        if (!name.empty() && std::ranges::any_of(lobby.seats, [&](const auto& seat) { return seat.rider.name == name; }))
            visible |= 1u << lane;
    }
    // S 10007460 in both editions publishes results without departed riders.
    // A native link can disappear after the final field mask; compare names,
    // not compacted lobby lanes, and never add later joins to the old result.
    bool changed = false;
    for (auto& sheet : sheets_) {
        if (!sheet.standings.retain_lanes(visible, &sheet != &sheets_.back())) continue;
        sheet.table = MenuResults(font_, table_, sheet.standings.rows, sheet.standings.human_row);
        changed = true;
    }
    return changed;
}

QRectF NetworkSummary::focus_bounds(int index) const {
    if (index < 0 || index >= int(page().controls.size())) return {};
    const auto& c = page().controls[index];
    return sprites_.at(c.mesh).bounds(position(c));
}

int NetworkSummary::hit(QPointF point) const {
    for (int i = int(page().controls.size()) - 1; i >= 0; --i)
        if (focus_bounds(i).contains(point)) return i;
    return -1;
}

int NetworkSummary::navigate(int from, int dx, int dy) const {
    return menu_neighbor(from, dx, dy, int(page().controls.size()), [&](int i) { return focus_bounds(i); });
}

void NetworkSummary::draw(QPainter& painter, int focus, double seconds, bool reduce_motion) const {
    sheets_[current_].table.draw(painter, font_, sprites_, table_, seconds, reduce_motion);
    if (totals()) font_.draw(painter, {table_.position.x, 550}, review_label_, 1, 500);
    for (int i = 0; i < int(page().controls.size()); ++i) {
        const auto& c = page().controls[i];
        const auto& button = i == focus ? sprites_.at(c.mesh + "_focus") : sprites_.at(c.mesh);
        button.draw(painter, position(c));
    }
}

bool NetworkSummary::choose(int index) {
    if (index == panel().back) return back();
    if (index != panel().ok) return false;
    if (totals()) return true;
    select(current_ + 1);
    return false;
}

bool NetworkSummary::back() {
    if (!current_) return true;
    select(current_ - 1);
    return false;
}
} // namespace boarder
