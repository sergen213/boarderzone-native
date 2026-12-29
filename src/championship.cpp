#include "championship.hpp"
#include "camera_history_json.hpp"
#include "snapshot.hpp"
#include <algorithm>
#include <cmath>
#include <ctime>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>

namespace boarder {
namespace {
using nlohmann::json;
constexpr std::array<std::string_view, 4> qualifier_names{"skip", "time", "air", "pipe"};
constexpr std::array mountains{"alpine", "forest", "village"};
constexpr std::array slopes{"easy", "medium", "hard"};
constexpr std::array<std::string_view, 4> downhill_lighting{"day", "night", "sunset", "cloudy"};
constexpr std::array<std::string_view, 4> qualifying_lighting{"day", "cloudy", "sunset", "night"};
// A full roster can have 4,096 opponents as well as the local player.
constexpr std::size_t metadata_limit = 32 * 1024;

std::uint32_t read_draw_word(const json& value, const char* error) {
    if (!value.is_number_unsigned() || value > std::numeric_limits<std::uint32_t>::max())
        throw std::runtime_error(error);
    return value.get<std::uint32_t>();
}

std::string item_key(std::string_view id) {
    auto key = resource_key(id);
    if (key.contains('/')) throw std::runtime_error("Expected a saved item name, not a path");
    return key;
}

fs::path profile_root(const fs::path& input) {
    auto path = fs::absolute(input).lexically_normal();
    if (!path.has_filename()) path = path.parent_path();
    if (!path.has_filename()) throw std::runtime_error("Choose a championship folder name");
    return path;
}

void validate_standings(const Championship& session) {
    const auto& orders = session.standings.disciplines;
    const auto count = session.career.opponents.size() + 1;
    bool active = false;
    for (std::size_t column = 0; column < orders.size(); ++column) {
        const auto& order = orders[column];
        if (order.empty()) continue;
        if (active || order.size() != count || (session.qualifier && column != 0))
            throw std::runtime_error("Invalid championship standings");
        active = true;
        std::vector<bool> seen(count);
        int previous_club = 0, previous_points = 0;
        for (const auto id : order) {
            if (id >= count || seen[id]) throw std::runtime_error("Invalid championship rider order");
            seen[id] = true;
            const auto& current = session.player(id).standings[column];
            const auto points = session.standings.points(session.career, column, id);
            if (previous_club > current.club || (previous_club == current.club && previous_points < points))
                throw std::runtime_error("Championship standings disagree with the save");
            previous_club = current.club;
            previous_points = points;
        }
    }
}

void validate(const Championship& session) {
    const auto& human = session.career.human;
    const int club = human.standings[0].club;
    if (session.career.completed[0] >= mountains.size() || club < 1 || club > 3 ||
        session.highest_club < club || session.highest_club > 3)
        throw std::runtime_error("Invalid championship stage");
    if (session.career.completed[2] >= 3 || session.career.completed[3] >= 3)
        throw std::runtime_error("Invalid exhibition stage");
    if (!std::ranges::contains(downhill_lighting, session.lighting))
        throw std::runtime_error("Invalid championship lighting");
    validate_standings(session);
    if (session.cold_race &&
        ((session.qualifier != Qualifier::Skip && session.qualifier != Qualifier::BigAir &&
          session.qualifier != Qualifier::Halfpipe) || session.qualifying_placement))
        throw std::runtime_error("Cold race requires a Skip or trick grid without qualifying placement");
    if (session.qualifying_placement && session.qualifier != Qualifier::Time && session.qualifier != Qualifier::Skip)
        throw std::runtime_error("Qualifying placement requires a Time or Skip grid");
    if (!session.qualifying_observer.samples.empty() && !session.qualifying_placement)
        throw std::runtime_error("Qualifying observer history requires a warm placement");
    if (!session.qualifier) return;
    const auto grid = race_grid(session.career);
    if (session.grid.results.size() != grid.size() || session.grid.order.size() != grid.size() ||
        !std::ranges::is_permutation(grid, session.grid.order))
        throw std::runtime_error("Qualifying grid does not match the club roster");
    for (const auto& entry : session.grid.results) {
        if (!std::isfinite(entry.seconds) || !std::isfinite(entry.finish_seconds) || !std::isfinite(entry.score) ||
            !std::ranges::all_of(entry.components, [](float value) { return std::isfinite(value); }))
            throw std::runtime_error("Invalid qualifying result");
    }
}

json session_data(const Championship& session) {
    json data{{"version", 4}, {"seed", session.seed}, {"lighting", session.lighting},
              {"highest_club", session.highest_club}, {"has_unlocks", session.unlocks.has_value()},
              {"standing_order", json::array()}};
    if (session.fixed_clock) data["fixed_clock"] = *session.fixed_clock;
    write_camera_history(data, session.qualifying_observer);
    // A live name-keyed table cannot be reconstructed from its order alone.
    // Reopen those series from the saved roster as the original menu does.
    auto& orders = data["standing_order"];
    for (std::size_t i = 0; i < session.standings.disciplines.size(); ++i) {
        if (session.standings.live_points[i].empty()) orders.push_back(session.standings.disciplines[i]);
        else orders.push_back(json::array());
    }
    if (session.qualifier) {
        data["qualifier"] = qualifier_name(*session.qualifier);
        if (session.cold_race) data["cold_race"] = true;
        if (session.qualifying_placement) data["qualifying_placement"] = *session.qualifying_placement;
        if (!session.grid.defaulted_file.empty()) data["defaulted_file"] = session.grid.defaulted_file;
        data["order"] = session.grid.order;
        auto& results = data["results"] = json::array();
        for (const auto& row : session.grid.results) {
            results.push_back({{"seconds", row.seconds}, {"score", row.score}, {"finished", row.finished},
                               {"components", row.components}});
            if (*session.qualifier == Qualifier::Time) results.back()["finish_seconds"] = row.finish_seconds;
        }
    }
    return data;
}
} // namespace

std::string_view qualifier_name(Qualifier type) { return qualifier_names.at(std::size_t(type)); }
Qualifier parse_qualifier(std::string_view name) {
    const auto it = std::ranges::find(qualifier_names, name);
    if (it == qualifier_names.end()) throw std::runtime_error("Choose a qualifier: time, air, pipe or skip");
    return Qualifier(it - qualifier_names.begin());
}

std::string career_character(const CareerPlayer& player) {
    return "data/characters/" + item_key(player.character) + "/plrcnf.txt";
}
std::string career_board(const CareerPlayer& player) {
    return "data/boards/" + item_key(player.board) + "/boardcnf.txt";
}

std::string_view Championship::draw_lighting(LightingDraw event) {
    // B/E 41e42e swaps Night and Cloudy relative to practice (41dac7),
    // the next race (41c1b1), and the separate Exhibition game (436f75, 4373eb).
    const auto& choices = event == LightingDraw::Qualification ? qualifying_lighting : downhill_lighting;
    const auto drawn = choices[career_random(seed) % choices.size()];
    if (event != LightingDraw::Exhibition) lighting = drawn;
    return drawn;
}

std::uint32_t Championship::load_clock() const {
    return fixed_clock ? *fixed_clock : static_cast<std::uint32_t>(std::time(nullptr));
}

void Championship::reopen_downhill_standings() {
    // B/E 405a9e -> 41c280: clear the old table and rank rivals before the
    // human on ties. An empty table is seeded from the saved roster on use.
    standings.clear(static_cast<std::size_t>(Discipline::Downhill));
}

void Championship::enter_series(Discipline discipline) {
    // Consecutive rounds of one series retain the previous tie order.
    for (std::size_t i = 0; i < standings.disciplines.size(); ++i)
        if (i != std::size_t(discipline)) standings.clear(i);
    if (discipline == Discipline::Downhill) enable_current_level();
}

void Championship::enable_current_level() {
    // B/E 41c53d makes the scheduled difficulty selectable independently
    // of the Arcade track mask and board unlocks awarded on promotion.
    if (unlocks) unlocks->levels.at(career.human.standings[0].club - 1) = true;
}

std::string Championship::course() const {
    // B 41c280: race count advances the venue; club selects the difficulty.
    return std::string("data/levels/") + mountains.at(career.completed[0]) + "/tracks/" +
           slopes.at(career.human.standings[0].club - 1) + "/resource_config.txt";
}
const CareerPlayer& Championship::player(std::size_t id) const {
    return id == career.opponents.size() ? career.human : career.opponents.at(id);
}

void Championship::recover_unlocks(const Installation& game) {
    if (unlocks) return;
    // Native v1 sessions retained only the highest downhill club.
    unlocks = read_unlocks(game);
    for (int club = 2; club <= highest_club; ++club) promote_unlocks(*unlocks, club);
}

void Championship::equip(const Installation& game, std::string_view board) {
    if (qualifier) throw std::runtime_error("Finish your qualified race before changing boards");
    recover_unlocks(game);
    const auto selected = item_key(board);
    for (const auto& [id, enabled] : unlocks->boards) {
        if (!enabled || item_key(id) != selected) continue;
        game.require("data/boards/" + selected + "/boardcnf.txt");
        career.human.board = id;
        return;
    }
    throw std::runtime_error("Board not unlocked in this profile");
}

void Championship::skip_qualification(const Installation& game) {
    qualify_for_race(game, Qualifier::Skip, {});
    cold_race = true;
}

void Championship::qualify_for_race(const Installation& game, Qualifier type, QualifyingResult human) {
    if (qualifier) throw std::runtime_error("Already qualified: race before qualifying again");
    if (type != Qualifier::Skip && !human.finished) throw std::runtime_error("Finish qualifying first");
    auto next = seed;
    grid = qualify(game, course(), career, type, human, next);
    enter_series(Discipline::Downhill);
    seed = next;
    qualifier = type;
    cold_race = false;
    qualifying_placement.reset();
    qualifying_observer = {};
}

RoundResult Championship::finish_race(std::span<const std::size_t> order) {
    if (!qualifier) throw std::runtime_error("Qualify or skip qualifying before racing");
    const auto result = award_race(career, order, seed, standings);
    // B/E 41f27c..41f28a: award the other heats before drawing for the next race.
    draw_lighting(LightingDraw::Downhill);
    if (unlocks && career.human.standings[0].club > result.previous_club)
        promote_unlocks(*unlocks, career.human.standings[0].club);
    highest_club = std::max(highest_club, career.human.standings[0].club);
    // B/E 420261 rebuilds the schedule and enables its difficulty
    // after every season transfer, including relegation and staying put.
    if (result.ceremony) enable_current_level();
    grid = {};
    qualifier.reset();
    cold_race = false;
    qualifying_placement.reset();
    qualifying_observer = {};
    return result;
}

json round_summary(const RoundResult& round) {
    json result{{"place", round.place}, {"points", round.points}, {"standing", round.standing},
                {"previous_club", round.previous_club}, {"ceremony", round.ceremony}};
    if (round.ceremony) {
        auto& ranking = result["ranking"] = json::array();
        for (const auto& entry : round.ranking)
            ranking.push_back({{"name", entry.name}, {"points", entry.points}});
    }
    return result;
}

json Championship::summary() const {
    const auto& human = career.human;
    json report{{"name", human.name}, {"character", human.character}, {"board", human.board},
                {"course", course()}, {"lighting", lighting}, {"revision", revision}, {"club", human.standings[0].club},
                {"points", human.standings[0].points}, {"completed", career.completed[0]},
                {"highest_club", highest_club}, {"opponents", career.opponents.size()}};
    if (unlocks) {
        auto& available = report["unlocks"];
        available["available_tracks"] = unlocks->track_mask;
        available["levels"] = unlocks->levels;
        auto& boards = available["boards"] = json::array();
        for (const auto& [id, enabled] : unlocks->boards)
            if (enabled) boards.push_back(id);
    }
    for (const auto discipline : {Discipline::BigAir, Discipline::Halfpipe}) {
        const auto index = static_cast<std::size_t>(discipline);
        const auto& standing = human.standings[index];
        auto& event = report["exhibitions"][discipline == Discipline::BigAir ? "air" : "pipe"];
        event = {{"course", event_course(career, discipline)}, {"club", standing.club},
                 {"points", standing.points}, {"completed", career.completed[index + 1]}};
        auto& table = event["standings"] = json::array();
        for (const auto id : club_ranking(career, discipline, standings)) {
            const auto& rider = player(id);
            table.push_back({{"name", rider.name}, {"human", &rider == &human},
                             {"points", standings.points(career, index, id)}});
        }
    }
    const auto entrants = race_grid(career);
    const auto& order = qualifier ? grid.order : entrants;
    if (qualifier) report["qualifier"] = qualifier_name(*qualifier);
    if (!grid.defaulted_file.empty()) report["defaulted_file"] = grid.defaulted_file;
    auto& rows = report["grid"] = json::array();
    for (const auto id : order) {
        const auto& rider = player(id);
        json row{{"name", rider.name}, {"points", rider.standings[0].points}, {"human", &rider == &human}};
        if (qualifier && *qualifier != Qualifier::Skip) {
            const auto& placed = grid.results.at(std::ranges::find(entrants, id) - entrants.begin());
            if (*qualifier == Qualifier::Time) {
                row["seconds"] = placed.seconds;
                row["finish_seconds"] = placed.finish_seconds;
            } else {
                row["score"] = placed.score;
                row["components"] = placed.components;
            }
        }
        rows.push_back(std::move(row));
    }
    return report;
}

Championship load_championship(const fs::path& directory) {
    Championship session;
    const auto path = profile_root(directory);
    session.revision = latest_revision(path);
    const auto root = snapshot_directory(path, session.revision);
    require_directory(root);
    require_directory(root / "Saved_Data");
    const auto metadata = root / "session.json";
    const auto save = root / "Saved_Data/Savegame_0.sav";
    if (!fs::is_regular_file(fs::symlink_status(metadata)) || !fs::is_regular_file(fs::symlink_status(save)) ||
        fs::file_size(metadata) > metadata_limit) throw std::runtime_error("Invalid championship files");
    const auto data = json::parse(std::ifstream(metadata));
    const auto& version = data.at("version");
    if (!version.is_number_unsigned() || version < 1 || version > 4)
        throw std::runtime_error("Unsupported championship version");
    session.career = version < 4 ? read_legacy_native_career(save) : read_career(save);
    if (version == 2 || (version >= 3 && data.at("has_unlocks").get<bool>()))
        session.unlocks = load_unlocks(root / "Saved_Data");
    const auto load_order = [&](const json& ids, std::vector<std::size_t>& order) {
        if (!ids.is_array() || ids.size() > session.career.opponents.size() + 1)
            throw std::runtime_error("Invalid championship order");
        order.reserve(ids.size());
        for (const auto& id : ids) {
            if (!id.is_number_unsigned() || id > session.career.opponents.size())
                throw std::runtime_error("Invalid championship rider");
            order.push_back(id.get<std::size_t>());
        }
    };
    if (version >= 3) {
        const auto& orders = data.at("standing_order");
        auto& disciplines = session.standings.disciplines;
        if (!orders.is_array() || orders.size() != disciplines.size())
            throw std::runtime_error("Invalid championship standings");
        for (std::size_t i = 0; i < disciplines.size(); ++i) load_order(orders[i], disciplines[i]);
    }
    session.seed = read_draw_word(data.at("seed"), "Invalid championship seed");
    if (const auto fixed_clock = data.find("fixed_clock"); fixed_clock != data.end())
        session.fixed_clock = read_draw_word(*fixed_clock, "Invalid championship fixed clock");
    if (const auto cold_race = data.find("cold_race"); cold_race != data.end()) {
        if (!cold_race->is_boolean()) throw std::runtime_error("Invalid championship cold race flag");
        session.cold_race = cold_race->get<bool>();
    }
    if (const auto placement = data.find("qualifying_placement"); placement != data.end())
        session.qualifying_placement = read_draw_word(*placement, "Invalid qualifying placement");
    session.qualifying_observer = read_camera_history(data);
    // Earlier snapshots didn't store the daytime. Keep the initial Day without consuming a draw.
    if (data.contains("lighting")) session.lighting = data.at("lighting").get<std::string>();
    const auto& highest = data.at("highest_club");
    if (!highest.is_number_unsigned() || highest > 3) throw std::runtime_error("Invalid highest club");
    session.highest_club = highest.get<int>();
    if (data.contains("qualifier")) {
        session.qualifier = parse_qualifier(data.at("qualifier").get<std::string>());
        load_order(data.at("order"), session.grid.order);
        if (data.contains("defaulted_file"))
            session.grid.defaulted_file = resource_key(data.at("defaulted_file").get<std::string>());
        for (const auto& row : data.at("results")) {
            const auto split = row.at("seconds").get<float>();
            // Older snapshots stored a single time and the already-selected grid.
            session.grid.results.push_back({split, row.at("score").get<float>(), row.at("finished").get<bool>(),
                row.at("components").get<std::array<float, 4>>(), row.value("finish_seconds", split)});
        }
    }
    validate(session);
    return session;
}

void require_career_items(const Installation& game, const Career& career) {
    const auto check = [&](const CareerPlayer& player) {
        game.require(career_character(player));
        game.require(career_board(player));
    };
    check(career.human);
    for (const auto& player : career.opponents) check(player);
}

namespace {
void write_player_slot(const fs::path& saves, const Career& career, CareerFormat format) {
    write_new(saves / "Savegame_0.sav", encode_career(career, format));
    write_new(saves / "Saved_Players.txt", encode_player_index({{0, career.human.name}}));
}
} // namespace

void save_championship(const fs::path& directory, Championship& session) {
    validate(session);
    Snapshot next(profile_root(directory), session.revision);
    write_player_slot(next.saves(), session.career, CareerFormat::NativeSnapshot);
    if (session.unlocks) write_unlocks(next.saves(), *session.unlocks);
    const auto metadata = session_data(session).dump();
    if (metadata.size() > metadata_limit) throw std::runtime_error("Championship metadata too large");
    write_new(next.directory() / "session.json", metadata);
    session.revision = next.publish();
}

fs::path championship_profile_path(const fs::path& game_root, const fs::path& directory) {
    if (!directory.is_absolute() || directory.native().contains('\0') ||
        std::ranges::contains(directory, fs::path("..")))
        throw std::runtime_error("Choose an absolute championship folder without parent references.");
    const auto path = profile_root(directory);
    const auto relative = path.lexically_relative(game_root);
    if (relative.empty() || *relative.begin() != "..")
        throw std::runtime_error("Choose a championship folder outside the game installation.");
    // Do not canonicalize a remembered path: a replaced parent could silently
    // redirect a resume or a new snapshot into an entirely different tree.
    fs::path prefix;
    for (const auto& part : path) {
        prefix /= part;
        const auto status = fs::symlink_status(prefix);
        if (!fs::exists(status)) break;
        if (fs::is_symlink(status)) throw std::runtime_error("Linked championship folder: " + prefix.string());
    }
    return path;
}

namespace {
Championship profile_to_copy(const fs::path& game_root, const fs::path& source, const fs::path& to,
                             std::optional<unsigned> revision) {
    const auto from = championship_profile_path(game_root, source);
    const auto relative = to.lexically_relative(from);
    if (relative.empty() || *relative.begin() != ".." || fs::exists(fs::symlink_status(to)))
        throw std::runtime_error("Choose a new folder outside the source profile.");
    if (fs::exists(fs::symlink_status(to.parent_path() / "round-1")))
        throw std::runtime_error("Choose a folder outside other championship profiles.");
    auto copy = load_championship(from);
    if (revision && copy.revision != *revision) throw std::runtime_error("Save changed: reopen the profile before copying.");
    return copy;
}
} // namespace

void copy_championship(const fs::path& game_root, const fs::path& source, unsigned revision,
                       const fs::path& destination, std::string name) {
    const auto to = championship_profile_path(game_root, destination);
    auto copy = profile_to_copy(game_root, source, to, revision);
    if (name.find_first_not_of(' ') == std::string::npos) throw std::runtime_error("Enter a player name.");
    copy.career.human.name = std::move(name);
    copy.revision = 0;
    save_championship(to, copy);
}

void export_championship(const Installation& game, const fs::path& game_root, const fs::path& source,
                         const fs::path& destination, ClubPromotions promotions, std::optional<unsigned> revision) {
    const auto to = championship_profile_path(game_root, destination);
    auto session = profile_to_copy(game_root, source, to, revision);
    require_career_items(game, session.career);
    session.recover_unlocks(game);
    promotions.apply(*session.unlocks);

    Workspace staging(to);
    const auto saves = staging.root / "Saved_Data";
    fs::create_directory(saves);
    write_windows_unlocks(saves, *session.unlocks, read_course_defaults(game));
    write_player_slot(saves, session.career, CareerFormat::Windows005);
    publish_save_folder(staging, to);
}
} // namespace boarder
