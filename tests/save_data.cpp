#include "save_data.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <nlohmann/json.hpp>

namespace {
namespace fs = std::filesystem;
using boarder::inspect_save_data;
using boarder::is_save_data;
using nlohmann::json;

struct Directory {
    fs::path root;
    Directory() {
        auto pattern = (fs::temp_directory_path() / "boarder-save-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create save fixture");
        root = pattern;
    }
    ~Directory() { std::error_code error; fs::remove_all(root, error); }

    json inspect(std::string_view name, std::string_view text) const {
        const auto file = root / name;
        std::ofstream output(file, std::ios::binary);
        output << text;
        output.close();
        if (!output) throw std::logic_error("Failed to write synthetic save");
        return inspect_save_data(file);
    }
    void reject(std::string_view name, std::string_view text) const {
        try { inspect(name, text); }
        catch (const std::runtime_error&) { return; }
        throw std::logic_error("Accepted invalid data in " + std::string(name));
    }
};

void profiles(const Directory& temp) {
    for (auto name : {"savegame_.sav", "savegame_-1.sav", "savegame_00.sav", "savegame_2147483648.sav",
                      "savegame_7.sav.bak", "savegame_7/8.sav", "../saved_players.txt", "custom.sav"}) {
        if (is_save_data(name)) throw std::logic_error("Accepted unsafe or unrelated save name");
    }
    const auto index = temp.inspect("Saved_Players.txt", "005 {\r\n\t\"0\",\"A, B\",\r\n\t\"17\",\"Zo\xeb\"\r\n}\r\n");
    if (index.at("players") != json::array({{{"slot", 0}, {"name", "A, B"}}, {{"slot", 17}, {"name", "Zoë"}}}))
        throw std::logic_error("Lost profile IDs or original single-byte names");
    if (!temp.inspect("Saved_Players.txt", "005 {}").at("players").empty())
        throw std::logic_error("Fabricated a player for an empty index");
    for (auto invalid : {R"(004 {"1","A"})", R"(005 {"../2","A"})", R"(005 {"1","A","1","B"})",
                         R"(005 {"1",A})", R"(005 {"1","A",})", R"(005 {"1"})", "005 {} extra"})
        temp.reject("saved_players.txt", invalid);
    temp.reject("custom.sav", "005 {}");
    temp.reject("saved_players.txt", "005 {}" + std::string(1024 * 1024, ' '));
}

void championship(const Directory& temp) {
    constexpr auto name = "Savegame_0.SAV";
    const std::string human = R"(005 {"Racer","Model","Deck",17,3,12,1,29,2,4,4294967295,2,1})";
    const std::string cpu = R"("Opponent","Other","Deck",9,1,8,2,7,3,)";
    const auto save = temp.inspect(name, human + "\r\n{\n" + cpu + "0.25,\n" + cpu + "5e-1\n}");
    const auto& player = save.at("human");
    const auto& opponents = save.at("cpu_players");
    if (save.at("slot") != 0 || player.at("name") != "Racer" || player.at("character") != "Model" ||
        player.at("board") != "Deck" || player.at("additional_counter") != 4294967295u ||
        player.at("championship") != json{{"points", 17}, {"club", 3}, {"races", 4}} ||
        player.at("ramp") != json{{"points", 12}, {"club", 1}, {"events", 2}} ||
        player.at("halfpipe") != json{{"points", 29}, {"club", 2}, {"events", 1}} ||
        opponents.at(0).at("rating") != 0.25 || opponents.at(1).at("rating") != 0.5 ||
        opponents.at(1).at("halfpipe") != json{{"points", 7}, {"club", 3}})
        throw std::logic_error("Mixed up player progress or CPU records");
    if (!temp.inspect(name, human + "{}").at("cpu_players").empty())
        throw std::logic_error("Fabricated an opponent");
    for (auto suffix : {"NaN}", "inf}", "1e200}", "}", "0.1,}", "0.1} extra"})
        temp.reject(name, human + "{" + cpu + suffix);
    temp.reject(name, human);
    temp.reject(name, "005 {}{}");
    temp.reject(name, R"(005 {"R","M","D",17,4,1,1,2,3,1,2,3,4}{})");
    temp.reject(name, R"(005 {"R","M","D",17,1,1,1,2,3,1,-2,3,4}{})");
    temp.reject(name, R"(005 {"R","M","D",17,1,1,1,2,3,1,4294967296,3,4}{})");
}

void settings(const Directory& temp) {
    const auto availability = temp.inspect("Available_Levels.txt", R"({"Hill",1, "Slope",0})");
    if (!availability.at("entries").at(0).at("available").get<bool>() ||
        availability.at("entries").at(1) != json{{"id", "Slope"}, {"available", false}} ||
        temp.inspect("Arcade_Player.txt", R"("First Last")").at("name") != "First Last" ||
        temp.inspect("Arcade_Player.txt", "\"\"").at("name") != "" ||
        temp.inspect("Control_Config.txt", "Joystick\r\n").at("device") != "Joystick")
        throw std::logic_error("Misread game settings");
    temp.reject("available_boards.txt", R"({"Deck",2})");
    temp.reject("available_levels.txt", R"({"Hill",1 "Slope",0})");
    temp.reject("arcade_player.txt", "\"Line\nbreak\"");
    temp.reject("control_config.txt", "Keyboard Mouse");
    temp.reject("control_config.txt", "Other");
}
} // namespace

int main() {
    try {
        Directory temp;
        profiles(temp);
        championship(temp);
        settings(temp);
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
