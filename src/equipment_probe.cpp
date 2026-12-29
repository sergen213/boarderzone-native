#include "equipment_probe.hpp"
#include "board_config.hpp"
#include "championship.hpp"
#include "live_ride.hpp"
#include "ride_objects.hpp"
#include "rider_config.hpp"
#include "roster_items.hpp"
#include "save_data.hpp"
#include "start_body.hpp"
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace boarder {
namespace {
using nlohmann::json;
constexpr auto course = "data/levels/village/ramp/resource_config.txt";
constexpr auto weather = "night";

struct Selection {
    std::size_t eligible = 0, exercised = 0, changes = 0, started = 0;
    std::string reason;
    std::vector<std::string> missing;

    void block(std::string_view why, std::string_view key = {}) {
        if (reason.empty()) reason = why;
        if (!key.empty() && !std::ranges::contains(missing, key)) missing.emplace_back(key);
    }

    json report() const {
        const bool pass = reason.empty() && changes > 0 && exercised >= 2 && exercised == eligible && started == exercised;
        json result{{"status", pass ? "PASS" : "BLOCKED"}, {"eligible", eligible}, {"exercised", exercised},
                    {"changes", changes}, {"started", started}};
        if (!pass) result["reason"] = !reason.empty() ? reason :
            eligible < 2 ? "Fewer than two eligible choices" : "Not all eligible choices reached a real start";
        if (!missing.empty()) result["missing"] = missing;
        return result;
    }
};

void require_equipment(bool condition, std::string_view error, std::string_view item, std::string_view board = {}) {
    if (condition) return;
    auto message = std::string(error) + std::string(item);
    if (!board.empty()) message += " + " + std::string(board);
    throw std::runtime_error(message);
}

// Installation::require identifies unavailable transitive assets. Do not
// downgrade malformed loads or mismatched selection/start state to BLOCKED.
bool with_assets(Selection& selection, auto&& action) {
    try {
        action();
        return true;
    } catch (const std::runtime_error& error) {
        constexpr std::string_view missing_file = "Missing game file: ";
        const std::string_view message = error.what();
        if (message.starts_with(missing_file))
            selection.block("An installed asset required by the equipment check is unavailable",
                            message.substr(missing_file.size()));
        else if (message == "Missing scene setting: Player_Start_Location" ||
                 message == "Solo downhill needs both a start and a finish gate")
            selection.block(message, course_content_directory(course) + "object_data.txt");
        else if (message == "Incomplete career character roster" || message == "No career opponents configured")
            selection.block(message);
        else throw;
        return false;
    }
}

void expect_rejection(auto&& select, std::string_view reason, const std::string& item) {
    try {
        select();
    } catch (const std::runtime_error& error) {
        if (error.what() == reason) return;
        throw;
    }
    throw std::runtime_error("Career accepted ineligible equipment: " + item);
}

std::string draft_name(const Installation& game) {
    auto reserved = opponent_names(game);
    if (const auto it = game.files().find("saved_data/saved_players.txt"); it != game.files().end()) {
        const auto index = inspect_save_data(it->second);
        for (const auto& row : index.at("players")) reserved.push_back(row.at("name").get<std::string>());
    }
    for (unsigned i = 0;; ++i) {
        auto name = "Equip" + std::to_string(i);
        if (!std::ranges::contains(reserved, name)) return name;
    }
}

bool finite(glm::dvec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

void check_start(const Installation& game, RideSpawn spawn, std::string_view character, std::string_view board, json& pairs) {
    LiveRide ride(game, course, character, board, weather);
    const auto start = start_body(ride.terrain(), spawn, read_start_tuning({game, character}));
    const auto& frame = ride.frame();
    const auto& equipment = ride.board_config();
    const auto& attachment = ride.physics_board();
    const BoardConfig expected(game, board);
    const auto pose = ride.pose();
    require_equipment(frame.tick == 0 && frame.phase == RacePhase::awaiting_start &&
                      frame.position == start.body.position && frame.velocity == start.velocity.linear &&
                      frame.speed == start.speed, "Incorrect equipped starting body: ", character, board);
    require_equipment(ride.sampler().player_config() == character && !pose.positions.empty() &&
                      std::ranges::all_of(pose.positions, finite), "Incorrect equipped starting rig: ", character, board);
    require_equipment(equipment.path == board && equipment.material_file == expected.material_file &&
                      equipment.triangle_file == expected.triangle_file &&
                      equipment.friction.normal_scale == expected.friction.normal_scale &&
                      equipment.friction.direction_scale == expected.friction.direction_scale &&
                      equipment.speed_scale == expected.speed_scale && finite(attachment.position) &&
                      std::ranges::all_of(attachment.rotation, [](float v) { return std::isfinite(v); }),
                      "Incorrect equipped starting board: ", character, board);
    pairs.push_back({{"character", character}, {"board", board}});
}

std::string board_choice(const std::string& id) {
    return resource_key("data/boards/" + id + "/boardcnf.txt");
}

void exercise(const Installation& game, Selection& riders, Selection& boards, json& character_details,
              json& board_details, json& pairs) {
    Unlocks initial;
    if (!with_assets(boards, [&] { initial = read_unlocks(game); })) {
        riders = boards;
        return;
    }
    const auto enabled = [](const auto& item) { return item.second; };
    const auto first = std::ranges::find_if(initial.boards, enabled);
    const auto initial_count = static_cast<std::size_t>(std::ranges::count_if(initial.boards, enabled));
    boards.eligible = initial_count;
    board_details["initially_unlocked"] = initial_count;
    board_details["initially_locked"] = initial.boards.size() - initial_count;
    if (first == initial.boards.end()) {
        riders.block("There is no initially unlocked board for a new career");
        boards.block(riders.reason);
        return;
    }
    const auto first_board = board_choice(first->first);

    std::vector<std::string> excluded;
    std::vector<std::string> candidates;
    std::string name;
    if (!with_assets(riders, [&] {
            const auto entries = read_settings(game.require("data/characters/player_types.txt"));
            for (const auto& entry : entries) {
                auto path = resource_key(text(entry.children, "player_config_file"));
                if (!std::ranges::contains(playable_riders, roster_item_id(path))) excluded.push_back(std::move(path));
                else candidates.push_back(std::move(path));
            }
            name = draft_name(game);
        })) {
        boards.block(riders.reason);
        boards.missing = riders.missing;
        return;
    }
    character_details["excluded_roster_entries"] = excluded.size();
    std::optional<RideSpawn> spawn;
    with_assets(riders, [&] {
        game.require(course);
        spawn = read_solo_spawn(game, course);
    });
    std::optional<Championship> anchor;
    bool anchor_started = false, roster_resolves = true;
    for (const auto id : playable_riders) {
        const auto expected = resource_key("data/characters/" + std::string(id) + "/plrcnf.txt");
        if (!std::ranges::contains(candidates, expected)) {
            riders.block("A menu rider is not in the installed career roster", expected);
            continue;
        }
        ++riders.eligible;
        if (!roster_resolves) continue;
        Championship draft;
        roster_resolves = with_assets(riders, [&] {
            draft.unlocks = initial;
            draft.career = create_career(game, name, expected, first_board, draft.seed);
            draft.equip(game, first->first);
        });
        if (!roster_resolves) continue;
        const auto& human = draft.player(draft.career.opponents.size());
        const auto character = career_character(human), board = career_board(human);
        require_equipment(human.name == name && character == expected && board == first_board,
                          "Career draft did not retain selected rider and board: ", expected, first_board);
        if (riders.exercised++) ++riders.changes;
        const bool started = spawn && with_assets(riders, [&] { check_start(game, *spawn, character, board, pairs); });
        riders.started += started;
        if (!anchor || (!anchor_started && started)) {
            anchor.emplace(std::move(draft));
            anchor_started = started;
        }
    }
    if (!anchor) {
        boards.block("No selectable rider resolved to a new career");
        boards.missing = riders.missing;
        return;
    }
    auto& profile = *anchor;
    auto expected_human = profile.career.human;
    const auto character = career_character(expected_human);
    for (const auto& path : excluded) {
        auto seed = profile.seed;
        expect_rejection([&] { create_career(game, name, path, first_board, seed); },
                         "Not a selectable race item: " + path, path);
    }
    character_details["excluded_rejections"] = excluded.size();
    for (const auto& [id, available] : initial.boards) {
        if (available) continue;
        expect_rejection([&] { profile.equip(game, id); }, "Board not unlocked in this profile", id);
        require_equipment(profile.career.human == expected_human, "Rejected board changed the career: ", id);
    }
    board_details["locked_rejections"] = initial.boards.size() - initial_count;

    auto& available = *profile.unlocks;
    std::vector<bool> selected(available.boards.size());
    boards.exercised = 1;
    boards.started = anchor_started;
    selected[static_cast<std::size_t>(first - initial.boards.begin())] = true;
    // 41fd3c / 420209 open a prefix at each promotion. A supplied saved list
    // can be shorter, reordered, or already have boards outside the prefix.
    constexpr std::size_t promotion_count[]{0, 0, 7, 10};
    for (int club = 1; club <= 3; ++club) {
        if (club > 1) promote_unlocks(available, club);
        require_equipment(available.boards.size() == initial.boards.size(), "Promotion resized the board list: ", first_board);
        for (std::size_t i = 0; i < available.boards.size(); ++i) {
            const auto& [id, open] = available.boards[i];
            const auto& [initial_id, initial_open] = initial.boards[i];
            require_equipment(id == initial_id && open == (initial_open || i < promotion_count[club]),
                              "Promotion changed the board eligibility unexpectedly: ", id);
            if (!open || selected[i]) continue;
            selected[i] = true;
            profile.equip(game, id);
            expected_human.board = id;
            const auto& human = profile.player(profile.career.opponents.size());
            const auto board = career_board(human);
            require_equipment(human == expected_human && board == board_choice(id),
                              "Equipping a board did not retain the rider and selected board: ", id);
            ++boards.exercised;
            ++boards.changes;
            boards.started += spawn && with_assets(boards, [&] { check_start(game, *spawn, character, board, pairs); });
        }
    }
    boards.eligible = static_cast<std::size_t>(std::ranges::count_if(available.boards, enabled));
    board_details["unlocked_by_promotion"] = boards.eligible - initial_count;
    board_details["still_locked"] = initial.boards.size() - boards.eligible;
    if (!anchor_started) {
        boards.block("No selectable rider reached a real start on the initial board");
        for (const auto& key : riders.missing) boards.block(riders.reason, key);
    }
    profile.equip(game, first->first);
    expected_human.board = first->first;
    require_equipment(profile.career.human == expected_human && career_board(profile.career.human) == first_board,
                      "Reselecting the original board did not restore the initial loadout: ", first_board);
}
} // namespace

nlohmann::json check_equipment(const Installation& game) {
    Selection riders, boards;
    json character_details = json::object(), board_details = json::object(), pairs = json::array();
    exercise(game, riders, boards, character_details, board_details, pairs);
    auto characters = riders.report(), decks = boards.report();
    characters.update(std::move(character_details));
    decks.update(std::move(board_details));
    const bool pass = characters.at("status") == "PASS" && decks.at("status") == "PASS";
    json result{{"status", pass ? "PASS" : "BLOCKED"}, {"characters", std::move(characters)},
                {"boards", std::move(decks)}, {"course", course}, {"weather", weather},
                {"started_pairs", pairs.size()}, {"pairs", std::move(pairs)},
                {"scope", "New career drafts and one in-memory career's board changes and promotion unlocks; "
                          "solo starting bodies and rigs only, with no GUI, race completion or save writes"}};
    if (!pass) result["reason"] = "One or both equipment selections could not be fully exercised";
    return result;
}
} // namespace boarder
