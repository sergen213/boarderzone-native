#include "race_menu.hpp"
#include "arcade.hpp"
#include "championship.hpp"
#include "controller_name.hpp"
#include "menu_keys.hpp"
#include "menu_model.hpp"
#include "menu_results.hpp"
#include "menu_progress.hpp"
#include "network_session.hpp"
#include "record_book.hpp"
#include "roster_items.hpp"
#include <QFile>
#include <QKeyEvent>
#include <QSettings>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <optional>
#include <stdexcept>

namespace boarder {
namespace {
constexpr std::string_view environments[]{"alpine", "forest", "village"};
constexpr std::string_view difficulties[]{"easy", "medium", "hard"};
constexpr std::string_view daytimes[]{"day", "cloudy", "sunset", "night"};
constexpr auto hall = "ID_HALL_OF_FAME_SEQUENCE";
constexpr auto credits = "TEXT_ID_CREDITS";
constexpr auto hall_group = "ID_HALL_OF_FAME_TRACK_SELECTION";
constexpr auto hall_button = "ID_HALL_OF_FAME_TRACK_SELECTION_TRACK_";
constexpr auto practice = "ID_PRACTISE_MENU_SEQUENCE";
constexpr auto attack = "ID_ARCADE_TIME_ATTACK_SEQUENCE";
constexpr auto race = "ID_ARCADE_RACE_SEQUENCE";
constexpr auto half_pipe = "ID_ARCADE_HALF_PIPE_SEQUENCE";
constexpr auto stadium_ramp = "ID_ARCADE_STADIUM_RAMP_SEQUENCE";
constexpr auto arcade_player_name = "ID_ARCADE_PLAYER_NAME";
constexpr auto host = "ID_MULTIPLAYER_NETWORK_RACE_START_GAME_SEQUENCE";
constexpr auto join = "ID_MULTIPLAYER_NETWORK_RACE_JOIN_GAME_SEQUENCE";
constexpr auto network_name = "ID_NET_PLAYER_NAME";
constexpr auto stop = "ID_STOP_SEQUENCE";
constexpr auto guide = "ID_GUIDE_RIDER_ENABLED_CHECK_BOX";
constexpr auto next = "ID_OK";
constexpr auto previous = "ID_BACK";
constexpr auto create_player = "ID_CREATE_PLAYER_SEQUENCE";
constexpr auto championship_equipment = "ID_CHAMPIONSHIP_EQUIPMENT";
 constexpr auto exhibition_equipment = "ID_OEE_EQUIPMENT";
 constexpr auto profile_name = "ID_PLAYER_1_NAME";
 constexpr int quality_segments = 5;
 constexpr int authored_name_limit = 9;
 constexpr std::string_view ghost_button = "ID_GHOST_PLAYER_", ghost_text = "TEXT_ID_GHOST_";

enum class Option { other, unknown, environment, track, hall_track, daytime, stance, ghost, guide };
struct RaceOption {
    Option kind;
    unsigned index = 0;
};

RaceOption numbered_option(std::string_view id, Option kind, std::string_view prefix, char first,
                           unsigned count, std::string_view suffix = {}) {
    if (id.size() == prefix.size() + 1 + suffix.size() && id.starts_with(prefix) && id.ends_with(suffix)) {
        const auto index = static_cast<unsigned>(id[prefix.size()] - first);
        if (index < count) return {kind, index};
    }
    return {Option::unknown};
}

RaceOption race_option(const MenuSelectionControl& control) {
    const std::string_view id = control.id;
    const auto& group = control.group;
    if (group == "ID_ENVIRONMENT_SELECTION")
        return numbered_option(id, Option::environment, "ID_ENVIRONMENT_SELECTION_ENVIRONMENT_", '1', std::size(environments));
    if (group == "ID_TRACK_SELECTION")
        return numbered_option(id, Option::track, "ID_TRACK_SELECTION_TRACK_", '1', std::size(difficulties));
    if (group == hall_group)
        return numbered_option(id, Option::hall_track, hall_button, '0', 5);
    if (group == "ID_DAYTIME_SELECTION") {
        constexpr std::string_view ids[]{
            "ID_DAYTIME_SELECTION_DAY", "ID_DAYTIME_SELECTION_CLOUDY",
            "ID_DAYTIME_SELECTION_SUNSET", "ID_DAYTIME_SELECTION_NIGHT",
        };
        const auto found = std::ranges::find(ids, id);
        return found == std::end(ids) ? RaceOption{Option::unknown} :
                                       RaceOption{Option::daytime, static_cast<unsigned>(found - ids)};
    }
    if (group == "ID_STANCE_SELECTION") {
        if (id == "ID_STANCE_SELECTION_REGULAR") return {Option::stance, 0};
        if (id == "ID_STANCE_SELECTION_GOOFY") return {Option::stance, 1};
        return {Option::unknown};
    }
    if (control.kind == "Menu_Check_Box") {
        if (id == guide) return {Option::guide};
        if (id.starts_with(ghost_button))
            return numbered_option(id, Option::ghost, ghost_button, '0', 5, "_ENABLED_CHECK_BOX");
    }
    return {Option::other};
}
QPointF anchor(const MenuSelectionControl& c) { return {c.position.x, c.position.y}; }
QRectF mesh_bounds(const MenuSprite& sprite, QPointF position) { return {position + sprite.origin, sprite.mesh_size}; }
std::string latin(const std::string& utf8) { return QString::fromStdString(utf8).toLatin1().toStdString(); }

bool interactive(const MenuSelectionControl& control) {
    // Main_Menu 1000cd70: the empty plate beside Forward cannot take focus.
    return control.id != "ID_DUMMY" && control.selectable();
}

bool name_field(std::string_view id) {
    return id == arcade_player_name || id == profile_name || id == network_name;
}

// Both editions' UIT editor checks the shared mask (10032aec) and caps
// the field at nine columns (10018053, 1001857c, 10018873).
bool editable_player_name(std::string_view label) {
    return label.size() <= authored_name_limit && label.find_first_not_of(authored_name_chars) == label.npos;
}

void append_name(std::string& label, const QString& text) {
    for (const auto ch : text) {
        if (label.size() >= authored_name_limit) break;
        if (const auto byte = ch.toLatin1(); authored_name_chars.contains(byte)) label.push_back(byte);
    }
}

bool direction_key(int key) {
    return key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down;
}

std::string board_config(const std::string& id) {
    return resource_key("data/boards/" + id + "/boardcnf.txt");
}

int board_quality(const Settings& board, const std::string& property) {
    // Main_Menu US 1002f430 / EU 1002f420: display ratings use exact property names.
    float fallback;
    if (property == "Sidecut_Radius") fallback = 1;
    else if (property == "Friction") fallback = 2;
    else if (property == "Flexibility") fallback = 3;
    else throw std::runtime_error("Illegal board quality property: " + property);
    const auto amount = number(board, property, fallback);
    if (amount < 0 || amount > quality_segments || std::trunc(amount) != amount)
        throw std::runtime_error("Invalid board quality: " + property);
    return static_cast<int>(amount);
}

std::string description(const fs::path& path) {
    std::ifstream input(path);
    std::string heading, content;
    if (fs::file_size(path) > 16384 || !(input >> heading) || heading != "Charasteristics" ||
        (input >> std::ws).get() != '{') throw std::runtime_error("Invalid item description: " + path.string());
    if (!std::getline(input, content, '}') || input.eof()) throw std::runtime_error("Missing item description");
    for (char& c : content) if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    return content;
}

std::string ghost_label(std::string_view id, const RecordBook& book) {
    const auto suffix = id.substr(ghost_text.size());
    if (suffix.empty() || static_cast<unsigned>(suffix.front() - '0') >= 5)
        throw std::runtime_error("Invalid ghost caption: " + std::string(id));
    unsigned slot = suffix.front() - '0';
    for (const auto& row : book.times()) {
        if (!row.has_replay) continue;
        if (slot) { --slot; continue; }
        if (id.ends_with("_NAME")) return latin(row.rider);
        if (id.ends_with("_DATE")) return latin(row.date);
        return standings_clock(row.times[2]);
    }
    return "-";
}
} // namespace

RaceMenu::RaceMenu(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
                   std::string_view action, const Unlocks& available, const ArtPack& pack)
    : game_(game), pack_(pack), font_(font), sprites_(sprites), strings_(strings),
      unlocks_{available.track_mask, available.levels, {}},
      offsets_(read_settings(game.require("supreme/main_menu/main_menu/menu_text_offsets.txt"))),
      choices_(read_course_defaults(game)), event_(action) {
    // Retain the board list only as selectable config paths, in saved order.
    for (const auto& [id, enabled] : available.boards)
        if (enabled) boards_.push_back(board_config(id));
    if (boards_.empty()) throw std::runtime_error("No unlocked board");
}

bool RaceMenu::equipment() const {
    return event_ == championship_equipment || event_ == exhibition_equipment;
}

bool RaceMenu::network() const {
    return event_ == host || event_ == join;
}

std::string_view RaceMenu::forward_id(std::size_t page_index) const {
    return equipment() || (event_ == hall && page_index == 2) ? previous : next;
}

void RaceMenu::load_page(std::string_view id) {
    const auto forward = forward_id(pages_.size());
    const auto& layout = pages_.emplace_back(menu_selection_page(game_, strings_, id));
    font_.include(layout.title);
    font_.include(layout.subtitle);
    bool found = false;
    for (const auto& c : layout.controls) {
        if (c.id == forward && (!equipment() || c.mesh == "forward_button")) found = true;
        for (const auto* key : {&c.mesh, &c.selected_mesh}) {
            if (key->empty() || c.kind == "Board_Logo") continue;
            if (!sprites_.contains(*key)) load_menu_sprites(sprites_, game_, *key, {}, {}, pack_);
            if (!sprites_.contains(*key) || ((interactive(c) || c.kind == "Quality_Bar") &&
                                            !sprites_.contains(*key + "_focus")))
                throw std::runtime_error("Missing control plane: " + *key);
        }
    }
    if (!found) throw std::runtime_error("Missing forward button on " + std::string(id));
}

void RaceMenu::load_equipment(const QSettings& prefs, std::string_view rider, std::string_view board) {
    choices_.goofy = prefs.value("goofy", choices_.goofy).toBool();
    if (const auto it = std::ranges::find(playable_riders, rider); it != playable_riders.end())
        character_ = it - playable_riders.begin();
    if (const auto it = std::ranges::find(boards_, board); it != boards_.end()) board_ = it - boards_.begin();
    else if (equipment()) {
        // The fitted board and the selector's current item are independent.
        // A fallback preview does not fit another board until an arrow is used.
        unavailable_fitted_board_ = board;
    }
    prepare(0);
}

RaceMenu::RaceMenu(const Installation& game, MenuFont& font, MenuSprites& sprites, const MenuStrings& strings,
                   const Championship& profile, Discipline discipline, const ArtPack& pack)
    : RaceMenu(game, font, sprites, strings,
               discipline == Discipline::Downhill ? championship_equipment : exhibition_equipment,
               profile.unlocks.value(), pack) {
    load_page(event_);
    const auto& human = profile.career.human;
    name_ = human.name;
    QSettings prefs("boarderzone-native", "viewer");
    prefs.beginGroup("originalMenu");
    load_equipment(prefs, human.character, career_board(human));
}

RaceMenu::RaceMenu(const Installation& game, const fs::path& root, MenuFont& font, MenuSprites& sprites,
                   const MenuStrings& strings, std::string_view action, bool modded,
                   std::span<const std::string> profile_names, std::optional<std::string>* saved_text, const ArtPack& pack)
    : RaceMenu(game, font, sprites, strings, action, menu_unlocks(game, root), pack) {
    auto steps = menu_sequence(game, action);
    if (event_ == hall) {
        if (steps.size() != 2 || steps.front() != "ID_HALL_OF_FAME_CHOOSE_TRACK" || steps.back() != "ID_HALL_OF_FAME_RESULTS")
            throw std::runtime_error("Invalid Hall of Fame sequence");
        steps.emplace_back(credits);
    } else if (network()) {
        // The host script places CREATE between board and track. The native
        // lobby needs the course up front, so defer connection until play.
        const bool master = event_ == host;
        if (steps.size() != (master ? 9u : 8u) ||
            steps[0] != (master ? "ID_MULTIPLAYER_NETWORK_RACE_CHOOSE_SERVER" :
                                  "ID_MULTIPLAYER_NETWORK_RACE_CHOOSE_GAME_TO_JOIN") ||
            steps[1] != "ID_NETWORK_RACE_CHOOSE_CHARACTER" || steps[2] != "ID_NETWORK_RACE_CHOOSE_BOARD" ||
            steps[3] != (master ? "ID_FUNCTION_NETWORK_RACE_CREATE_GAME" : "ID_FUNCTION_NETWORK_RACE_JOIN_GAME") ||
            (master && steps[4] != "ID_NETWORK_RACE_MASTER_CHOOSE_TRACK") ||
            steps[steps.size() - 4] != (master ? "ID_FUNCTION_NETWORK_RACE_MASTER_WAIT_FOR_GAME" :
                                                 "ID_FUNCTION_NETWORK_RACE_WAIT_FOR_GAME") ||
            steps[steps.size() - 3] != (master ? "ID_NETWORK_RACE_MASTER_RACE" : "ID_NETWORK_RACE_RACE") ||
            steps[steps.size() - 2] != "ID_MULTIPLAYER_NETWORK_RACE_TOTAL_RESULTS" ||
            steps.back() != "ID_FUNCTION_NETWORK_RACE_CLOSE_CONNECTION")
            throw std::runtime_error("Invalid network race sequence: " + event_);
        load_page(steps[1]);
        load_page(steps[2]);
        if (master) load_page(steps[4]);
    } else {
        const auto terminal = event_ == create_player ? "ID_FUNCTION_CREATE_PLAYER" :
                              event_ == practice ? "ID_PRACTISE_RACE" : "ID_ARCADE_RACE";
        if (steps.size() < 2 || steps.back() != terminal)
            throw std::runtime_error("Invalid game sequence: " + event_);
        steps.pop_back();
    }
    if (!network()) for (const auto& step : steps) load_page(step);
    if ((event_ == create_player || network()) && !std::ranges::any_of(pages_.front().controls, [&](const auto& control) {
            return control.id == (network() ? network_name : profile_name) && control.kind == "Menu_Text_Field";
        })) throw std::runtime_error("Missing player name field for " + event_);
    QSettings prefs("boarderzone-native", "viewer");
    prefs.beginGroup(network() ? "originalMenu/network" : "originalMenu");
    if (event_ == create_player) {
        // 404260..4043b2 seeds the field from the new profile, not Arcade.
        name_ = "Player";
        reserved_names_ = opponent_names(game);
        reserved_names_.insert(reserved_names_.end(), profile_names.begin(), profile_names.end());
    } else {
        if (!modded && event_ != practice && !network()) records_ = default_installation().parent_path() / "records";
        const auto restore = [&](const char* field, auto values, std::string& out) {
            const auto value = prefs.value(field).toString().toStdString();
            if (std::ranges::contains(values, value)) out = value;
        };
        restore("environment", std::span(environments), choices_.environment);
        if (event_ == hall) {
            const auto saved = prefs.value("hallTrack", choices_.hall_track).toUInt();
            if (saved < 5) choices_.hall_track = saved;
            prepare(0);
            return;
        }
        restore("difficulty", std::span(difficulties), choices_.difficulty);
        restore("weather", std::span(daytimes), choices_.weather);
        if (!track_available(unlocks_, choices_.difficulty)) {
            const auto available = std::ranges::find_if(difficulties, [&](auto id) { return track_available(unlocks_, id); });
            if (available != std::end(difficulties)) choices_.difficulty = *available;
        }
        if (network()) {
            // US 448cff GetUserNameA -> 448dc6 ID_NET_PLAYER_NAME. Don't
            // disclose a system login to peers, even on the first visit.
            name_ = prefs.value(event_ == host ? "hostName" : "guestName").toString().toStdString();
            if (!valid_race_name(name_)) name_ = event_ == host ? "Host" : "Guest";
        } else {
            choices_.ghosts = prefs.value("ghosts", choices_.ghosts).toUInt() & 31;
            choices_.guide = prefs.value("guide", choices_.guide).toBool();
            const auto saved = prefs.value("name");
            name_ = saved.isValid() ? saved.toString().toStdString() : arcade_name(game, "");
        }
        if (network() || event_ == race || event_ == attack || event_ == half_pipe || event_ == stadium_ramp) {
            if (saved_text && *saved_text) {
                field_text_ = &saved_text->value();
                if (network()) name_ = QString::fromLatin1(field_text_->data(), field_text_->size()).toStdString();
            } else {
                field_text_ = saved_text ? &saved_text->emplace() : &local_text_;
                // Preserve existing network identities, including longer native
                // nicknames. UIT 10018d00 replays Arcade text through the editor.
                if (network()) *field_text_ = latin(name_);
                else append_name(*field_text_, QString::fromStdString(name_));
            }
        }
    }
    auto rider = prefs.value("character").toString().toStdString();
    auto board = prefs.value("board").toString().toStdString();
    if (rider.empty()) rider = choices_.character;
    if (board.empty()) board = board_config(choices_.board);
    load_equipment(prefs, rider, board);
}
RaceMenu::~RaceMenu() = default;

void RaceMenu::select_network_course(const RaceRules& rules) {
    if (event_ != host) throw std::logic_error("Only a host can select the network course");
    if (!valid_race_course(rules.course) || !std::ranges::contains(daytimes, rules.weather))
        throw std::logic_error("Invalid network course selection");
    // Both editions put environment, difficulty and weather on the final
    // host setup page. Reuse that page without starting another rider setup.
    const std::string_view path = rules.course;
    constexpr auto venue = std::string_view("data/levels/").size();
    const auto tracks = path.find("/tracks/", venue);
    const auto difficulty = tracks + std::string_view("/tracks/").size();
    choices_.environment = path.substr(venue, tracks - venue);
    choices_.difficulty = path.substr(difficulty, path.find('/', difficulty) - difficulty);
    choices_.weather = rules.weather;
    pages_.erase(pages_.begin(), pages_.end() - 1);
    course_only_ = true;
    prepare(0);
}

bool RaceMenu::animated() const {
    return model_ || (results_ && results_->scrolling());
}

std::string RaceMenu::course() const {
    if (event_ == practice) return "data/levels/practice/tracks/easy/resource_config.txt";
    if (event_ == hall) {
        const auto venue = "data/levels/" + choices_.environment;
        if (choices_.hall_track < 3)
            return venue + "/tracks/" + std::string(difficulties[choices_.hall_track]) + "/resource_config.txt";
        return venue + (choices_.hall_track == 3 ? "/halfpipe/" : "/ramp/") + "resource_config.txt";
    }
    if (event_ == race || event_ == attack || event_ == host) return default_course(choices_);
    return "data/levels/" + choices_.environment +
           (event_ == half_pipe ? "/halfpipe/" : "/ramp/") + "resource_config.txt";
}
std::string RaceMenu::player() const {
    return resource_key("data/characters/" + std::string(playable_riders[character_]) + "/plrcnf.txt");
}

void RaceMenu::prepare(std::size_t page_index, std::size_t board_index) {
    const auto& layout = pages_.at(page_index);
    std::unique_ptr<MenuModel> model;
    std::unique_ptr<MenuResults> results;
    Settings board;
    const MenuSelectionControl* board_preview = nullptr;
    std::optional<RecordBook> book;
    std::vector<Item> items(layout.controls.size());
    const auto character_path = player();
    const auto directory = [](const std::string& file) { return file.substr(0, file.rfind('/') + 1); };
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& c = layout.controls[i];
        auto& item = items[i];
        item.text = c.label;
        if (c.kind == "Menu_Results_Shower") {
            results = std::make_unique<MenuResults>(game_, strings_, font_, c, records_, page_index == 2 ? "" : course());
        } else if (c.id == "TEXT_ID_SELECTED_TRACK") {
            const auto id = hall_button + std::to_string(choices_.hall_track);
            const auto& controls = pages_.front().controls;
            const auto track = std::ranges::find(controls, id, &MenuSelectionControl::id);
            if (track == controls.end()) throw std::runtime_error("Missing Hall of Fame track");
            auto venue = choices_.environment;
            venue.front() = char(std::toupper(static_cast<unsigned char>(venue.front())));
            item.text = strings_.at("TEXT_ID_" + venue + "_" + track->type + "_" + track->level);
        } else if (c.kind == "Character_Shower") {
            model = std::make_unique<MenuModel>(game_, c, character_path, pack_);
        } else if (c.kind == "Board_Shower" || c.kind == "Board_Logo" || c.kind == "Quality_Bar") {
            if (board.empty()) board = read_settings(game_.require(directory(boards_[board_index]) + "menu_board_cnf.txt"));
            if (c.kind == "Board_Shower") board_preview = &c;
            else if (c.kind == "Board_Logo")
                load_menu_sprites(item.normal, game_, c.mesh, text(board, "logo_texture"), {}, pack_);
            else {
                item.quality = board_quality(board, c.property);
                const auto offset = vector3(offsets_, "quality_bar_label_offset");
                item.label_offset = {offset.x, offset.y};
                item.label_scale = number(offsets_, "quality_bar_label_scale");
            }
        } else if (c.kind == "Track_Radio_Button") {
            load_menu_sprites(item.normal, game_, c.plate_mesh, c.track_texture(false, choices_.environment), {}, pack_);
            load_menu_sprites(item.down, game_, c.plate_mesh, c.track_texture(true, choices_.environment), {}, pack_);
            if (!item.normal.contains(c.plate_mesh + "_focus") || !item.down.contains(c.plate_mesh) ||
                !item.down.contains(c.plate_mesh + "_focus")) throw std::runtime_error("Incomplete track plate");
            // Main_Menu US 100299d0 / EU 100299c0 checks the down renderer
            // type (already required by the layout parser) and the plate mesh.
            const auto offset = vector3(offsets_, c.plate_mesh == "track_plate_small" ?
                "small_track_radio_button_label_offset" : "track_radio_button_label_offset");
            item.label_offset = {offset.x, offset.y};
        } else if (c.id == "TEXT_ID_CHARACTER_NAME")
            item.text = character_display_name(game_, playable_riders[character_]);
        else if (c.id == "TEXT_ID_CHARACTER_INFO") {
            const auto& files = game_.files();
            const auto bio = files.find(directory(character_path) + "info_" + menu_language(game_) + ".txt");
            // BoarderZ 457d00 / Supreme 457be0 return the rider key on a missing
            // biography, without trying another language.
            if (bio == files.end()) item.text = playable_riders[character_];
            else item.text = description(bio->second);
        } else if (c.id == "TEXT_ID_BOARD_INFO") item.text = description(game_.require(directory(boards_[board_index]) + "info.txt"));
        else if (c.id.starts_with(ghost_text)) {
            if (!book) book.emplace(game_, course(), records_);
            item.text = ghost_label(c.id, *book);
        } else if (field_text_ && (c.id == arcade_player_name || c.id == network_name)) item.text = *field_text_;
        else if (name_field(c.id)) item.text = latin(name_);
        else if (c.kind == "Menu_Button" && c.id != credits) item.text.clear();
        if (interactive(c)) {
            const auto& sprite = sprites_.at(c.mesh);
            const auto position = anchor(c);
            if (c.kind == "Track_Radio_Button") {
                // SR_UIT 100107a0 builds each box from the ordinary mesh.
                // Focus changes draw style, and selection paints a different
                // layer (Main_Menu 1000eaf0); neither replaces the component box.
                item.bounds = mesh_bounds(sprite, position);
                item.plate_bounds = mesh_bounds(item.normal.at(c.plate_mesh), position);
            } else {
                const auto offset = vector3(offsets_, c.kind == "Menu_Check_Box" ? "check_box_label_offset" :
                    c.kind == "Menu_Radio_Button" ? "radio_button_label_offset" : "button_label_offset");
                item.label_offset = {offset.x, offset.y};
                // UIT 100194a0 tests the ordinary renderer's inner region.
                // The separate ghost record captions do not enlarge it.
                item.bounds = c.kind == "Menu_Check_Box" ? mesh_bounds(sprite, position) : sprite.bounds(position);
            }
        }
        font_.include(item.text);
    }
    if (board_preview) {
        if (step_ == page_index && model_) {
            model_->set_board(game_, board);
            model = std::move(model_);
        } else model = std::make_unique<MenuModel>(game_, *board_preview, board, pack_);
        quality_start_ = -1;
    }
    board_ = board_index;
    model_ = std::move(model);
    results_ = std::move(results);
    items_ = std::move(items);
    step_ = page_index;
    editing_ = false;
    select();
}

void RaceMenu::select() {
    for (std::size_t i = 0; i < items_.size(); ++i) {
        const auto& c = page().controls[i];
        auto& item = items_[i];
        bool& checked = item.checked;
        // US 44496c..444aef, EU 44495c..444adf: reject exact matches
        // against the player index and the AI roster by disabling Forward.
        if (event_ == create_player && !step_ && c.id == next)
            item.enabled = !name_.empty() && !std::ranges::contains(reserved_names_, name_);
        if (network() && !course_only_ && !step_ && c.id == next) item.enabled = valid_race_name(name_);
        const auto [option, index] = race_option(c);
        switch (option) {
        case Option::unknown:
            // A layout edit cannot turn an unrecognized ID into a stock option.
            item.enabled = checked = false;
            break;
        case Option::environment: checked = choices_.environment == environments[index]; break;
        case Option::track:
            item.enabled = track_available(unlocks_, difficulties[index]);
            checked = item.enabled && choices_.difficulty == difficulties[index];
            break;
        case Option::hall_track: checked = choices_.hall_track == index; break;
        case Option::daytime: checked = choices_.weather == daytimes[index]; break;
        case Option::stance: checked = choices_.goofy == (index != 0); break;
        case Option::ghost: checked = choices_.ghosts & (1u << index); break;
        case Option::guide: checked = choices_.guide; break;
        case Option::other: break;
        }
    }
}

int RaceMenu::initial_focus() const {
    const auto& controls = page().controls;
    const auto button = forward_id(step_);
    const auto index = std::ranges::find(controls, button, &MenuSelectionControl::id) - controls.begin();
    if (items_[index].enabled) return int(index);
    return int(std::ranges::find(controls, network() ? network_name : profile_name, &MenuSelectionControl::id) - controls.begin());
}
int RaceMenu::hit(QPointF point) const {
    // Main_Menu 1000eab0 checks the component, then the attached plate.
    for (int i = int(items_.size()) - 1; i >= 0; --i) {
        const auto& item = items_[i];
        if (item.enabled && (item.bounds.contains(point) || item.plate_bounds.contains(point))) return i;
    }
    return -1;
}
int RaceMenu::navigate(int from, int dx, int dy) const {
    // UIT 1000f1d0/1000f220 use the component's inner bound, without the plate.
    return menu_neighbor(from, dx, dy, int(items_.size()), [&](int i) {
        return items_[i].enabled ? items_[i].bounds : QRectF{};
    });
}

bool RaceMenu::focused_name_field(int index) const {
    return field_text_ && index >= 0 && page().controls[index].id == (network() ? network_name : arcade_player_name);
}

RaceMenu::KeyAction RaceMenu::edit_focused_name(QKeyEvent& event, int focus) {
    auto& label = *field_text_;
    const auto previous_size = label.size();
    if (event.key() == Qt::Key_Backspace) {
        if (!label.empty()) label.pop_back();
    } else {
        append_name(label, event.text());
    }
    publish_focused_name(focus, label.size() != previous_size);
    // UIT 10018f60 calls the typing hook even for rejected bytes. Arrows
    // also continue to the normal UI_Menu shortcut; Enter and Escape do
    // not close the focused field in either edition.
    return direction_key(event.key()) ? KeyAction::typed_and_pass : KeyAction::typed;
}

void RaceMenu::publish_focused_name(int focus, bool changed) {
    const auto& label = *field_text_;
    if (changed) {
        font_.include(label);
        items_[focus].text = label;
        if (network()) {
            // US 444ed0 / EU 444ec0 publish the literal draft, including
            // an empty string. Only an admissible peer name enables Forward.
            name_ = QString::fromLatin1(label.data(), label.size()).toStdString();
            select();
        }
    }
    // Main_Menu 1000f8f0 publishes after every press, not only successful
    // edits. US 444ca0/447c30, EU 444c90/447c20 keep the field's empty text
    // but set the race name to Your Name. Leaving setup does not undo it.
    if (!network() && (changed || !arcade_text_published_)) {
        arcade_text_published_ = true;
        const auto value = label.empty() ? QStringLiteral("Your Name") :
                                           QString::fromLatin1(label.data(), label.size());
        if (auto name = value.toStdString(); name != name_) {
            name_ = std::move(name);
            QSettings("boarderzone-native", "viewer").setValue("originalMenu/name", value);
        }
    }
}

RaceMenu::KeyAction RaceMenu::edit_controller_focused_name(QWidget* parent, int focus) {
    if (focus < 0 || std::size_t(focus) >= items_.size() || !items_[focus].enabled) return KeyAction::pass;
    const auto& control = page().controls[focus];
    if (control.kind != "Menu_Text_Field") return KeyAction::pass;
    const bool buffered = focused_name_field(focus);
    if (!buffered && (event_ != create_player || control.id != profile_name)) return KeyAction::pass;

    const auto result = edit_controller_name(parent, buffered ? QString::fromLatin1(field_text_->data(), field_text_->size())
                                                               : QString::fromStdString(name_), authored_name_limit);
    if (!result) return KeyAction::update;
    if (!buffered) {
        // Keep the profile row ready for physical typing after Apply.
        // An arrow still leaves text entry and moves focus normally.
        editing_ = true;
        return publish_profile_name(*result);
    }

    auto label = result->toLatin1().toStdString();
    const bool changed = label != *field_text_;
    if (changed) *field_text_ = std::move(label);
    publish_focused_name(focus, changed);
    return changed ? KeyAction::typed : KeyAction::update;
}

RaceMenu::KeyAction RaceMenu::edit(QKeyEvent& event, int focus) {
    if (results_ && (event.key() == Qt::Key_Up || event.key() == Qt::Key_Down))
        return results_->scroll(event.key() == Qt::Key_Up ? -1 : 1) ? KeyAction::update : KeyAction::pass;
    if (focused_name_field(focus)) return edit_focused_name(event, focus);
    if (!editing_) return KeyAction::pass;
    // UIT::Text_Field receives characters, but does not consume the
    // directional shortcuts dispatched afterwards by UI_Menu.
    if (direction_key(event.key())) {
        editing_ = false;
        return KeyAction::pass;
    }
    if (event.key() == Qt::Key_Escape || event.key() == Qt::Key_Return || event.key() == Qt::Key_Enter) {
        editing_ = false;
        return KeyAction::update;
    }
    auto candidate = QString::fromStdString(name_);
    if (event.key() == Qt::Key_Backspace) candidate.chop(1);
    else candidate += event.text();
    return publish_profile_name(candidate);
}

RaceMenu::KeyAction RaceMenu::publish_profile_name(const QString& candidate) {
    auto value = candidate.toStdString();
    if (value == name_) return KeyAction::update;
    const auto label = candidate.toLatin1().toStdString();
    if (editable_player_name(label)) {
        font_.include(label);
        name_ = std::move(value);
        for (std::size_t i = 0; i < items_.size(); ++i)
            if (name_field(page().controls[i].id)) items_[i].text = label;
        select();
        return KeyAction::typed;
    }
    return KeyAction::update;
}

RaceMenu::Action RaceMenu::back() {
    // Board arrows call Select_Item immediately (Main_Menu 1000dbac).
    // US 44769c..4477d5 / EU -10h updates the active Championship or OEE
    // rider before ID_BACK, so leaving by keyboard also keeps the change.
    if (equipment()) return Action::play;
    if (network() && std::ranges::contains(page().controls, stop, &MenuSelectionControl::id))
        return Action::stop;
    if (!step_) return Action::back;
    prepare(event_ == hall ? 0 : step_ - 1);
    return Action::page;
}
RaceMenu::Action RaceMenu::choose(int index) {
    const auto& c = page().controls.at(index);
    if (!items_[index].enabled) return Action::update;
    editing_ = c.id == profile_name;
    if (c.id == stop && network()) return back();
    if (c.id == previous) return back();
    if (c.id == credits) {
        prepare(2);
        return Action::page;
    }
    if (c.id == next) {
        if (event_ == hall) {
            if (step_) return Action::back;
            prepare(1);
            return Action::page;
        }
        if (step_ + 1 == pages_.size()) return Action::play;
        prepare(step_ + 1);
        return Action::page;
    }
    // Original Select callbacks publish the selected field immediately.
    // Never save a whole page on Back: Practice has no course selector,
    // and Hall of Fame does not own the race difficulty.
    const auto publish = [&](const char* key, const QVariant& value) {
        if (!network()) QSettings("boarderzone-native", "viewer").setValue(key, value);
    };
    if (c.kind == "Prev_Next_Button") {
        const auto advance = [&](std::size_t index, std::size_t count) {
            return (index + (c.direction ? 1 : count - 1)) % count;
        };
        if (c.item_type == "Character") {
            character_ = advance(character_, playable_riders.size());
            prepare(step_);
            if (!equipment()) publish("originalMenu/character", QString::fromLatin1(playable_riders[character_].data()));
        } else {
            // 1000dd14..1000dd4a wraps and skips unavailable entries.
            const auto selected = advance(board_, boards_.size());
            if (selected != board_) prepare(step_, selected);
            else if (unavailable_fitted_board_.empty()) return Action::update;
            unavailable_fitted_board_.clear();
            if (!equipment()) publish("originalMenu/board", QString::fromStdString(boards_[board_]));
        }
        return Action::update;
    }
    const auto [option, ordinal] = race_option(c);
    switch (option) {
    case Option::environment:
        choices_.environment = environments[ordinal];
        if (c.kind != "Track_Radio_Button") prepare(step_);
        publish("originalMenu/environment", QString::fromStdString(choices_.environment));
        break;
    case Option::track:
        choices_.difficulty = difficulties[ordinal];
        publish("originalMenu/difficulty", QString::fromStdString(choices_.difficulty));
        break;
    case Option::hall_track:
        choices_.hall_track = ordinal;
        publish("originalMenu/hallTrack", choices_.hall_track);
        break;
    case Option::daytime:
        choices_.weather = daytimes[ordinal];
        publish("originalMenu/weather", QString::fromStdString(choices_.weather));
        break;
    case Option::stance:
        choices_.goofy = ordinal != 0;
        publish("originalMenu/goofy", choices_.goofy);
        break;
    case Option::ghost:
        choices_.ghosts ^= 1u << ordinal;
        publish("originalMenu/ghosts", choices_.ghosts);
        break;
    case Option::guide:
        choices_.guide = !choices_.guide;
        publish("originalMenu/guide", choices_.guide);
        break;
    case Option::unknown:
    case Option::other: return Action::update;
    }
    select();
    return Action::update;
}

NewPlayer RaceMenu::new_player() const {
    return {name_, player(), unavailable_fitted_board_.empty() ? boards_[board_] : unavailable_fitted_board_, choices_.goofy};
}

void RaceMenu::network_choices(NetworkOptions& options) const {
    if (!network() || step_ + 1 != pages_.size() || (!course_only_ && !valid_race_name(name_)))
        throw std::logic_error("Incomplete network race selection");
    if (event_ == host) {
        const auto config = course();
        if (!course_unlocked(unlocks_, config)) throw std::runtime_error("Choose an unlocked track");
        game_.require(config);
        options.rules.course = config;
        options.rules.weather = choices_.weather;
    }
    if (course_only_) return;
    options.rider = {name_, player(), boards_[board_], choices_.goofy};
    QSettings prefs("boarderzone-native", "viewer");
    prefs.beginGroup("originalMenu/network");
    if (event_ == host) {
        prefs.setValue("environment", QString::fromStdString(choices_.environment));
        prefs.setValue("difficulty", QString::fromStdString(choices_.difficulty));
        prefs.setValue("weather", QString::fromStdString(choices_.weather));
    }
    prefs.setValue("character", QString::fromLatin1(playable_riders[character_].data()));
    prefs.setValue("board", QString::fromStdString(boards_[board_]));
    prefs.setValue("goofy", choices_.goofy);
    prefs.setValue(event_ == host ? "hostName" : "guestName", QString::fromStdString(name_));
}

RaceLoading RaceMenu::loading() const {
    // Both hosts' game callbacks supply the event at race +c4 before
    // 4254d0 adds the localized “Get ready for” prefix.
    std::string_view event_id;
    if (event_ == practice) event_id = "TEXT_ID_PRACTISE";
    else if (event_ == race) event_id = "TEXT_ID_RACE";
    else if (event_ == attack) event_id = "TEXT_ID_TIME_ATTACK";
    else if (event_ == half_pipe) event_id = "TEXT_ID_HALF_PIPE";
    else if (event_ == stadium_ramp) event_id = "TEXT_ID_RAMP";
    else throw std::logic_error("Not a local race selection");
    return race_loading(strings_, course(), event_id);
}

QStringList RaceMenu::arguments() const {
    if (event_ == create_player || equipment() || network()) throw std::logic_error("Player setup does not start a race");
    const auto config = course();
    if (!course_unlocked(unlocks_, config)) throw std::runtime_error("Choose an unlocked track");
    game_.require(config);
    QStringList args{"--play-course", QString::fromStdString(config), "--rider", QString::fromStdString(player()),
                     QString::fromStdString(boards_[board_]), "--weather", QString::fromStdString(choices_.weather)};
    if (event_ != practice) {
        // A cleared editor already published "Your Name"; 41887e uses the
        // character only when the race setting itself is still empty.
        const auto name = !name_.empty() ? QString::fromStdString(name_) :
                                           QString::fromLatin1(playable_riders[character_].data());
        args << "--name" << name;
    }
    if (!records_.empty()) args << "--record-book" << QFile::decodeName(records_.c_str());
    if (choices_.goofy) args << "--goofy";
    if (event_ == race) args << "--arcade";
    else if (choices_.guide) args << "--menu-guide";
    if (event_ == attack) args << "--time-attack" << "--menu-ghosts" << QString::number(choices_.ghosts);
    return args;
}

void RaceMenu::draw(QPainter& painter, int focus, double seconds, bool reduce_motion) const {
    for (int i = 0; i < int(items_.size()); ++i) {
        const auto& item = items_[i];
        const auto& c = page().controls[i];
        auto pos = anchor(c);
        if (c.kind == "Menu_Results_Shower") {
            results_->draw(painter, font_, sprites_, c, seconds, reduce_motion);
            continue;
        }
        if (c.kind == "Character_Shower" || c.kind == "Board_Shower") {
            model_->draw(painter, seconds, reduce_motion);
            continue;
        }
        if (c.kind == "Board_Logo") {
            item.normal.at(c.mesh).draw(painter, pos);
            continue;
        }
        if (c.kind == "Text_Shower") {
            if (c.id == "TEXT_ID_CHARACTER_INFO") {
                font_.draw_text_shower(painter, item.text, c);
            } else {
                const float width = c.id.starts_with(ghost_text) ? (c.id.ends_with("_NAME") ? 218 : 142) : c.width;
                font_.draw(painter, pos, item.text, c.scale, width);
            }
            continue;
        }
        if (c.kind == "Quality_Bar") {
            // 10014a10/10014b48: Move_After each plane, then paint the label over them.
            const auto& off = sprites_.at(c.mesh);
            const auto& on = sprites_.at(c.mesh + "_focus");
            const auto width = off.bounds({}).width();
            // The original sets all segments at once. Reveal them in order
            // on the club page, using the preview clock rather than frame count.
            if (quality_start_ < 0) quality_start_ = seconds;
            const bool animate = equipment() && !reduce_motion;
            for (int bar = 0; bar < quality_segments; ++bar) {
                const bool lit = bar < item.quality && (!animate || seconds - quality_start_ >= bar * .04);
                (lit ? on : off).draw(painter, pos + QPointF(width * bar, 0));
            }
            font_.draw(painter, pos + item.label_offset, item.text, item.label_scale, width * quality_segments);
            continue;
        }
        painter.save();
        if (!item.enabled) painter.setOpacity(.38);
        const auto& key = item.checked ? c.selected_mesh : c.mesh;
        const auto focused = i == focus || (editing_ && name_field(c.id));
        const auto& sprite = sprites_.at(focused ? key + "_focus" : key);
        sprite.draw(painter, pos);
        if (!c.plate_mesh.empty()) {
            const auto& plate = item.checked ? item.down : item.normal;
            plate.at(focused ? c.plate_mesh + "_focus" : c.plate_mesh).draw(painter, pos);
        }
        if (!item.text.empty()) {
            if (c.kind == "Track_Radio_Button") {
                // UIT 10011550/10019490 aligns against the ordinary button
                // renderer, even when selected or focused art is painted.
                const auto& ordinary = focused || item.checked ? sprites_.at(c.mesh) : sprite;
                font_.draw_button(painter, ordinary.bounds(pos), item.label_offset, item.text);
            } else {
                font_.draw(painter, pos + item.label_offset, item.text, 1, item.bounds.width() - item.label_offset.x() - 14);
            }
        }
        painter.restore();
    }
}
} // namespace boarder
