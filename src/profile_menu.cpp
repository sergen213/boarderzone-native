#include "profile_menu.hpp"
#include "menu_keys.hpp"
#include "player_info.hpp"
#include "race_menu.hpp"
#include "world_config.hpp"
#include <QFile>
#include <QMessageBox>
#include <QSettings>
#include <algorithm>
#include <ctime>
#include <stdexcept>

namespace boarder {
namespace {
constexpr auto new_player_id = "ID_CREATE_PLAYER_SEQUENCE";
constexpr auto delete_id = "ID_DELETE_PLAYER";
constexpr auto forward_id = "ID_OK";
constexpr auto back_id = "ID_BACK";
QPointF position(const MenuSelectionControl& c) { return {c.position.x, c.position.y}; }

std::string windows_slot_name(int slot) { return "savegame_" + std::to_string(slot) + ".sav"; }

MenuSelectionPage chooser(const Installation& game, const MenuStrings& strings, Discipline discipline) {
    const bool downhill = discipline == Discipline::Downhill;
    const auto sequence = menu_sequence(game, downhill ? "ID_CHAMPIONSHIP_SEQUENCE" : "ID_OEE_SEQUENCE");
    if (downhill ? sequence.size() != 2 || sequence.front() != "ID_CHOOSE_PLAYER" || sequence.back() != "ID_CHAMPIONSHIP_MENU"
                 : sequence.size() != 3 || sequence.front() != "ID_OEE_CHOOSE_HALF_PIPE_OR_STADIUM" ||
                   sequence[1] != "ID_OEE_CHOOSE_PLAYER" || sequence.back() != "ID_ONE_EVENT_EXHIBITION")
        throw std::runtime_error("Unsupported player selection sequence");
    return menu_selection_page(game, strings, sequence[sequence.size() - 2]);
}

bool confirm(QWidget* parent, const QString& text) {
    QMessageBox box(QMessageBox::Question, "Choose Player", text, QMessageBox::Yes | QMessageBox::Cancel, parent);
    box.setTextFormat(Qt::PlainText);
    box.setDefaultButton(QMessageBox::Cancel);
    return box.exec() == QMessageBox::Yes;
}
} // namespace

ProfileMenu::ProfileMenu(const Installation& game, const fs::path& root, MenuFont& font, MenuSprites& sprites,
                         const MenuStrings& strings, Discipline discipline, const fs::path& selected,
                         CareerRosterCursor* roster_cursor)
    : game_(game), root_(root), font_(font), sprites_(sprites), strings_(strings), discipline_(discipline),
      page_(chooser(game, strings, discipline)), profiles_(game, root), roster_cursor_(roster_cursor) {
    font_.include(page_.title);
    font_.include(page_.subtitle);
    font_.include(strings.at("TEXT_ID_NO_PLAYER"));
    const auto offsets = read_settings(game.require("supreme/main_menu/main_menu/menu_text_offsets.txt"));
    const auto offset = vector3(offsets, "button_label_offset");
    label_offset_ = {offset.x, offset.y};
    for (int i = 0; i < row_start(); ++i) {
        const auto& c = page_.controls[i];
        if (c.kind == "Menu_Selection_List") {
            if (list_ || c.item_type != "Player") throw std::runtime_error("Invalid player list: " + c.id);
            list_index_ = i;
            list_.emplace(game, c, sprites);
            continue;
        }
        if (c.kind != "Text_Shower" && c.kind != "Menu_Button" &&
            !(c.kind == "Prev_Next_Button" && c.item_type == "Player"))
            throw std::runtime_error("Unsupported player control: " + c.id);
        if (!sprites.contains(c.mesh)) load_menu_sprites(sprites, game, c.mesh);
        if (!sprites.contains(c.mesh) || (c.selectable() && !sprites.contains(c.mesh + "_focus")))
            throw std::runtime_error("Missing player control artwork: " + c.mesh);
        if (c.kind == "Menu_Button") font_.include(c.label);
    }
    if (!list_) throw std::runtime_error("Missing player list");
    for (const auto* id : {back_id, new_player_id, delete_id, forward_id}) button(id);
    load_entries(selected);
}

fs::path ProfileMenu::selected_path() const {
    const int current = list_->selected();
    return current < 0 ? fs::path{} : entries_[current].path;
}

void ProfileMenu::reload() {
    // The original reselects the active player after rebuilding the index.
    // Native folders and Windows slots can share a name, so keep the path.
    const int current = list_->selected();
    if (current < 0) return load_entries({});
    const auto selected = std::move(entries_[current]);
    load_entries(selected.path, selected.indexed_name);
}

void ProfileMenu::load_entries(const fs::path& selected, std::string_view selected_indexed_name) {
    entries_.clear();
    labels_.clear();
    names_.clear();
    warning_.clear();
    int active = 0;
    const auto add = [&](fs::path path, const Championship& profile, Source source, int slot = -1) {
        auto info = player_info(strings_, profile, discipline_);
        for (const auto& control : page_.controls)
            if (control.kind == "Text_Shower") font_.include(info.at(control.id));
        const auto& name = profile.career.human.name;
        auto label = QString::fromStdString(name).toLatin1().toStdString();
        if (source != Source::native) label += " (005) " + std::to_string(slot);
        font_.include(label);
        labels_.push_back(std::move(label));
        names_.push_back(name);
        if (path == selected && (selected_indexed_name.empty() || selected_indexed_name == name))
            active = int(entries_.size());
        entries_.push_back({std::move(path), source, slot, source == Source::native ? std::string{} : name, std::move(info)});
    };
    for (const auto& path : profiles_.folders()) {
        const fs::path folder(QFile::encodeName(path).toStdString());
        try {
            add(folder, profiles_.read(folder), Source::native);
        } catch (const std::exception& error) {
            if (warning_.isEmpty()) warning_ = "Cannot open " + path + ": " + QString::fromUtf8(error.what());
        }
    }
    try {
        // The chooser reloads the mutable index and slots, not the asset catalog
        // captured at startup. A folded slot path stays selected across case changes.
        const auto index = read_windows_player_index(game_);
        const WindowsSaveSlots save_files(index.players.empty() ? fs::path{} : index.directory);
        for (const auto& row : index.players) {
            try {
                const auto filename = windows_slot_name(row.slot);
                const auto file = save_files.find(filename);
                Championship preview;
                if (!file.empty()) {
                    preview.career = read_career(file);
                    require_career_items(game_, preview.career);
                }
                preview.career.human.name = row.name;
                add(root_ / "saved_data" / filename, preview,
                    file.empty() ? Source::windows_index : Source::windows_save, row.slot);
            } catch (const std::exception& error) {
                // An unavailable slot still reserves its name in the index.
                names_.push_back(row.name);
                if (warning_.isEmpty()) warning_ = QString::fromUtf8(error.what());
            }
        }
    } catch (const std::runtime_error& error) {
        // B 44c9f5 / E 44c9e5: an invalid version registers no Windows rows.
        // Native folders remain available even if the Windows index cannot be read.
        if (warning_.isEmpty()) warning_ = QString::fromUtf8(error.what());
    }
    list_->replace(active, int(entries_.size()));
}

int ProfileMenu::button(std::string_view id) const {
    const auto it = std::ranges::find(page_.controls, id, &MenuSelectionControl::id);
    if (it == page_.controls.end() || it->kind != "Menu_Button")
        throw std::runtime_error("Missing player button: " + std::string(id));
    return int(it - page_.controls.begin());
}

int ProfileMenu::initial_focus() const { return button(entries_.empty() ? new_player_id : forward_id); }

bool ProfileMenu::enabled(int index) const {
    if (index < 0 || index >= row_start()) return false;
    const auto& c = page_.controls[index];
    if (c.id == forward_id) return !entries_.empty();
    if (c.id == delete_id) return !entries_.empty() && entries_[list_->selected()].source == Source::native;
    if (c.kind == "Prev_Next_Button") return entries_.size() > 1;
    if (index == list_index_) return !entries_.empty();
    return c.id == back_id || c.id == new_player_id;
}

bool ProfileMenu::is_row(int index) const {
    if (index == list_index_) return !entries_.empty();
    return index >= row_start() && list_->contains(index - row_start());
}

QRectF ProfileMenu::focus_bounds(int index) const {
    if (is_row(index)) return list_->bounds();
    if (!enabled(index)) return {};
    const auto& c = page_.controls[index];
    return sprites_.at(c.mesh).bounds(position(c));
}

int ProfileMenu::hit(QPointF point) const {
    for (int i = row_start() - 1; i >= 0; --i) {
        if (!enabled(i)) continue;
        if (i == list_index_) {
            const int row = list_->hit(point);
            if (row >= 0) return row_start() + row;
        } else if (focus_bounds(i).contains(point)) return i;
    }
    return -1;
}

void ProfileMenu::hover(int index) {
    list_->hover(index >= row_start() ? index - row_start() : -1);
}

int ProfileMenu::navigate(int from, int dx, int dy) {
    if (is_row(from)) {
        if (dy && list_->step(from - row_start(), dy > 0)) return row_start() + list_->selected();
        from = list_index_;
    }
    list_->hover(-1);
    return menu_neighbor(from, dx, dy, row_start(), [&](int i) { return focus_bounds(i); });
}

void ProfileMenu::draw(QPainter& painter, int focus) const {
    const int current = list_->selected();
    for (int i = 0; i < row_start(); ++i) {
        const auto& c = page_.controls[i];
        if (i == list_index_) {
            list_->draw(painter, font_, labels_, is_row(focus));
            continue;
        }
        const bool caption = c.kind == "Text_Shower";
        if (!caption && !enabled(i)) painter.setOpacity(.38);
        const auto& panel = sprites_.at(c.mesh + (focus == i ? "_focus" : ""));
        panel.draw(painter, position(c));
        const auto rect = panel.bounds(position(c));
        if (caption) {
            const auto& value = current < 0 ? strings_.at("TEXT_ID_NO_PLAYER") : entries_[current].info.at(c.id);
            font_.draw(painter, rect.topLeft() + label_offset_, value, c.scale, c.width);
        } else if (c.id == new_player_id || c.id == delete_id) {
            // The plus and cross occupy the leading square of the artwork.
            const auto start = rect.topLeft() + QPointF(rect.height(), (rect.height() - 32) * .5);
            font_.draw(painter, start, c.label, 1, rect.width() - rect.height() - 2 * label_offset_.x());
        }
        painter.setOpacity(1);
    }
}

void ProfileMenu::create(const NewPlayer& player) {
    if (std::ranges::contains(names_, player.name)) throw std::runtime_error("Player name is already saved");
    auto cursor = roster_cursor_ ? *roster_cursor_ : CareerRosterCursor{};
    auto profile = new_championship(game_, root_, std::uint32_t(std::time(nullptr)), player.name, player.character, player.board,
                                    &cursor);
    const auto folder = profiles_.publish(profile);
    if (roster_cursor_) *roster_cursor_ = cursor;
    QSettings("boarderzone-native", "viewer").setValue("originalMenu/goofy", player.goofy);
    load_entries(folder);
}

bool ProfileMenu::select_row(int index) {
    return index >= row_start() && list_->press(index - row_start());
}

ProfileMenu::Action ProfileMenu::choose(QWidget* parent, int index) {
    if (select_row(index)) return Action::update;
    if (!enabled(index)) return Action::update;
    const auto& c = page_.controls[index];
    if (c.id == back_id) return Action::back;
    if (c.id == new_player_id) return Action::create;
    if (c.kind == "Prev_Next_Button") {
        list_->cycle(c.direction != 0);
    } else if (c.id == delete_id) {
        const int current = list_->selected();
        const auto& path = entries_[current].path;
        if (confirm(parent, QString("Remove %1 from the player list?\n\nYour saved rounds will remain at %2. "
                                    "Use Resume folder to restore the player.")
                            .arg(QString::fromLatin1(labels_[current]), QFile::decodeName(path.c_str())))) {
            if (!profiles_.forget(path)) throw std::runtime_error("Could not update the player list");
            // Both hosts' 403ef0 rebuild the chooser around the first survivor.
            load_entries({});
            return Action::refocus;
        }
    } else if (c.id == forward_id) {
        return Action::open;
    }
    return Action::update;
}

std::unique_ptr<ClubSession> ProfileMenu::open(QWidget* parent) {
    const auto& selected = entries_[list_->selected()];
    if (selected.source == Source::native)
        return std::make_unique<ClubSession>(game_, root_, profiles_, selected.path, discipline_);

    const bool first_save = selected.source == Source::windows_index;
    const QString question = first_save
        ? "No Windows save was found for %1 (slot %2). Start a native season without changing the original player list?"
        : "Import a native copy of %1 (Windows slot %2)? The original save will not change.";
    if (!confirm(parent, question.arg(QString::fromStdString(selected.indexed_name), QString::number(selected.slot))))
        return {};

    auto cursor = roster_cursor_ ? *roster_cursor_ : CareerRosterCursor{};
    Championship copy;
    try {
        // A newly created save or a changed index invalidates the description
        // the player confirmed. Never open a different person or silently reset progress.
        const auto index = read_windows_player_index(game_);
        const auto row = std::ranges::find(index.players, selected.slot, &WindowsPlayerSlot::slot);
        const auto filename = windows_slot_name(selected.slot);
        const auto file = WindowsSaveSlots(index.directory).find(filename);
        constexpr auto changed = "The Windows player or save changed. Check the selection and try again.";
        if (row == index.players.end() || row->name != selected.indexed_name || first_save != file.empty())
            throw std::runtime_error(changed);
        const auto seed = std::uint32_t(std::time(nullptr));
        copy = first_save ? start_indexed_championship(game_, root_, seed, index.directory / filename, &cursor)
                          : import_championship(game_, root_, seed, file);
        if (copy.career.human.name != selected.indexed_name) throw std::runtime_error(changed);
    } catch (const std::runtime_error& error) {
        reload();
        warning_ = QString::fromUtf8(error.what());
        return {};
    }
    if (first_save && discipline_ == Discipline::Downhill) copy.enable_current_level();
    auto folder = profiles_.publish(copy);
    if (first_save && roster_cursor_) *roster_cursor_ = cursor;
    load_entries(folder);
    return std::make_unique<ClubSession>(game_, root_, profiles_, std::move(folder), discipline_);
}
} // namespace boarder
