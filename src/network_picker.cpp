#include "network_picker.hpp"
#include "menu_keys.hpp"
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
QPointF position(const MenuSelectionControl& c) { return {c.position.x, c.position.y}; }

std::string course_label(const std::string& course) {
    const auto path = QString::fromStdString(course);
    auto label = path.section('/', 2, 2) + " / " + path.section('/', -2, -2);
    return label.replace('_', ' ').toLatin1().toStdString();
}
} // namespace

NetworkPicker::NetworkPicker(const Installation& game, MenuFont& font, MenuSprites& sprites,
                             const MenuStrings& strings, const NetworkOptions& options)
    : font_(font), sprites_(sprites),
      page_(menu_selection_page(game, strings, options.host ? "ID_MULTIPLAYER_NETWORK_RACE_CHOOSE_SERVER"
                                                            : "ID_MULTIPLAYER_NETWORK_RACE_CHOOSE_GAME_TO_JOIN")),
      host_(options.host), direct_address_(options.address), direct_port_(options.port) {
    font.include(page_.title);
    font.include(page_.subtitle);
    const auto offsets = read_settings(game.require("supreme/main_menu/main_menu/menu_text_offsets.txt"));
    const auto offset = vector3(offsets, "button_label_offset");
    label_offset_ = {offset.x, offset.y};

    // The shipped selectors leave the right column free. Use their caption
    // artwork for native connection controls, without changing the list IDs.
    const auto button = [&](const char* id, const char* label, float y) {
        auto& c = page_.controls.emplace_back();
        c.kind = "Menu_Button";
        c.id = id;
        c.label = label;
        c.mesh = "item_button";
        c.position = {560, y};
    };
    button("connection_settings", "Connection settings", 128);
    if (!host_) button("search_lan", "Search LAN", 200);

    bool back = false;
    const auto type = host_ ? "Server" : "Netgame";
    for (int i = 0; i < row_start(); ++i) {
        auto& c = page_.controls[i];
        if (c.kind == "Menu_Selection_List") {
            if (list_ || c.item_type != type) throw std::runtime_error("Invalid network list: " + c.id);
            list_.emplace(game, c, sprites);
            list_index_ = i;
            continue;
        }
        if (c.kind == "Menu_Button" && (c.id == "ID_BACK" || c.id == "ID_OK")) {
            if (c.id == "ID_OK") forward_ = i;
            else back = true;
            c.label.clear();
        } else if (c.kind != "Text_Shower" && !(c.kind == "Prev_Next_Button" && c.item_type == type) &&
                   c.id != "connection_settings" && c.id != "search_lan") {
            throw std::runtime_error("Unsupported network picker control: " + c.id);
        }
        font.include(c.label);
        if (!sprites.contains(c.mesh)) load_menu_sprites(sprites, game, c.mesh);
        if (!sprites.contains(c.mesh) || (c.selectable() && !sprites.contains(c.mesh + "_focus")))
            throw std::runtime_error("Missing network picker artwork: " + c.mesh);
    }
    if (!list_ || !back || forward_ < 0) throw std::runtime_error("Incomplete network picker");

    if (host_) {
        visibility_ = !options.allowlist.empty() ? "Private - allowed IPs only" :
                      options.advertise ? "Advertised on LAN" : "Unlisted - direct IP";
    } else {
        visibility_ = "Direct IP";
    }
    labels_.push_back(host_ ? direct_address_ : visibility_ + "  " + direct_address_);
    font.include(labels_.front());
    details_.push_back(strings.at("ID_IP_ADDRESS_STRING"));
    select(0);
}

void NetworkPicker::discovered(std::vector<ListedRace> races) {
    if (host_) return;
    races_ = std::move(races);
    labels_.resize(1);
    labels_.reserve(races_.size() + 1);
    for (const auto& race : races_) {
        labels_.push_back(QString::fromStdString(race.host).toLatin1().toStdString());
        font_.include(labels_.back());
    }
    // A refreshed ordinal need not represent the same server.
    list_->hover(-1);
    select(0);
}

void NetworkPicker::select(int row) {
    selected_ = row;
    list_->select(row, int(labels_.size()));
    details_.resize(1);
    if (row == 0) {
        details_.push_back(direct_address_);
        details_.push_back(direct_port_ ? "Port  " + std::to_string(direct_port_) : "Port  Automatic");
        details_.push_back(visibility_);
    } else {
        const auto& race = races_[row - 1];
        details_.push_back(race.address);
        details_.push_back("Port  " + std::to_string(race.port));
        details_.push_back("LAN  " + std::to_string(race.players) + " / " + std::to_string(race.capacity));
        details_.push_back(course_label(race.course));
    }
    for (const auto& line : details_) font_.include(line);
}

QRectF NetworkPicker::focus_bounds(int index) const {
    if (is_row(index) || index == list_index_) return list_->bounds();
    if (index < 0 || index >= row_start()) return {};
    const auto& c = page_.controls[index];
    if (!c.selectable() || (c.kind == "Prev_Next_Button" && labels_.size() == 1)) return {};
    return sprites_.at(c.mesh).bounds(position(c));
}

int NetworkPicker::hit(QPointF point) const {
    for (int i = row_start() - 1; i >= 0; --i) {
        if (i == list_index_) {
            const int row = list_->hit(point);
            if (row >= 0) return row_start() + row;
        } else if (focus_bounds(i).contains(point)) return i;
    }
    return -1;
}

void NetworkPicker::hover(int index) {
    list_->hover(is_row(index) ? index - row_start() : -1);
}

int NetworkPicker::navigate(int from, int dx, int dy) const {
    if (is_row(from)) from = list_index_;
    return menu_neighbor(from, dx, dy, row_start(), [&](int i) { return focus_bounds(i); });
}

NetworkPicker::Action NetworkPicker::choose(int index, NetworkOptions& options) {
    if (is_row(index)) {
        select(index - row_start());
        return Action::update;
    }
    if (focus_bounds(index).isEmpty()) return Action::update;
    const auto& c = page_.controls[index];
    if (c.id == "ID_BACK") return Action::back;
    if (c.id == "connection_settings") return Action::settings;
    if (c.id == "search_lan") return Action::discover;
    if (index == forward_) {
        // Back from character selection may change an advertised choice
        // to Direct. Restore the original address rather than the last row.
        options.address = selected_ ? races_[selected_ - 1].address : direct_address_;
        options.port = selected_ ? races_[selected_ - 1].port : direct_port_;
        return Action::proceed;
    }
    if (c.kind == "Prev_Next_Button") {
        const int count = int(labels_.size());
        select((selected_ + (c.direction ? 1 : count - 1)) % count);
    }
    return Action::update;
}

void NetworkPicker::draw(QPainter& painter, int focus, double, bool) const {
    for (int i = 0; i < row_start(); ++i) {
        const auto& c = page_.controls[i];
        if (i == list_index_) {
            list_->draw(painter, font_, labels_, focus == i || is_row(focus));
            continue;
        }
        const bool dim = c.kind == "Prev_Next_Button" && labels_.size() == 1;
        if (dim) {
            painter.save();
            painter.setOpacity(.38);
        }
        const auto& sprite = !dim && c.selectable() && i == focus ? sprites_.at(c.mesh + "_focus") : sprites_.at(c.mesh);
        const auto pos = position(c);
        sprite.draw(painter, pos);
        if (!c.label.empty()) {
            const auto rect = sprite.bounds(pos);
            const auto width = c.kind == "Text_Shower" ? c.width : rect.width() - 2 * label_offset_.x();
            font_.draw(painter, rect.topLeft() + label_offset_, c.label, c.scale, width);
        }
        if (dim) painter.restore();
    }
    const auto& plate = sprites_.at("item_button");
    QPointF pos(560, 304);
    for (const auto& line : details_) {
        plate.draw(painter, pos);
        const auto rect = plate.bounds(pos);
        font_.draw(painter, rect.topLeft() + label_offset_, line, .9f, rect.width() - 2 * label_offset_.x());
        pos.ry() += 60;
    }
}
} // namespace boarder
