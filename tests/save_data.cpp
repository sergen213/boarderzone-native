#include "save_data.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <nlohmann/json.hpp>

namespace {
namespace fs = std::filesystem;
using boarder::indexed_player_name;
using boarder::inspect_save_data;
using boarder::is_save_data;
using boarder::SaveLiteralMode;
using boarder::UnsupportedSaveIndexVersion;
using nlohmann::json;

struct Directory {
    fs::path root;
    Directory() {
        auto pattern = (fs::temp_directory_path() / "boarder-save-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create save fixture");
        root = pattern;
    }
    ~Directory() { std::error_code error; fs::remove_all(root, error); }

    json inspect(std::string_view name, std::string_view text,
                 SaveLiteralMode mode = SaveLiteralMode::Windows) const {
        const auto file = root / name;
        std::ofstream output(file, std::ios::binary);
        output << text;
        output.close();
        if (!output) throw std::logic_error("Failed to write synthetic save");
        return inspect_save_data(file, mode);
    }
    void reject(std::string_view name, std::string_view text,
                SaveLiteralMode mode = SaveLiteralMode::Windows) const {
        try { inspect(name, text, mode); }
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

    const auto escaped = temp.inspect("Saved_Players.txt", R"(005 {"\61\062","A\"{,}\\B\q\X\8\9"})");
    if (escaped.at("players") != json::array({{{"slot", 12}, {"name", "A\"{,}\\BqX89"}}}))
        throw std::logic_error("Lost a decoded name, escaped slot or record boundary");
    for (auto invalid : {R"(005 {"1","A","\61","B"})", R"(005 {"\056\056\0572","A"})",
                         R"(005 {"\0601","A"})", R"(005 {"1\x00","A"})"})
        temp.reject("saved_players.txt", invalid);
}

void windows_index(const Directory& temp) {
    constexpr auto name = "Saved_Players.txt";
    constexpr auto index = "005 {\r\n\t\"0\",\"First\",\r\n\t\"17\",\"Ren\xe9\"\r\n}\r\n\x1a"
                           "bytes after DOS EOF";
    temp.inspect(name, index);
    if (indexed_player_name(temp.root / name, temp.root / "SAVEGAME_17.SAV") != "René" ||
        indexed_player_name(temp.root / name, temp.root / "Savegame_3.sav"))
        throw std::logic_error("Indexed names did not follow the numbered slot");
    temp.reject(name, "005 {\r\n\t\"17\",\"Ren\xe9\"\x1a"
                      "}\r\n");
    temp.reject(name, index, SaveLiteralMode::LegacyNative);

    for (auto text : {"000 {}\r\n", "004 {}\r\n"}) {
        try { temp.inspect(name, text); }
        catch (const UnsupportedSaveIndexVersion&) { continue; }
        throw std::logic_error("Old player index was not distinguished from a malformed index");
    }
    for (auto text : {"004{}", "004x {}", "006 {}", "004", "005 {\"0\"}"}) {
        try { temp.inspect(name, text); }
        catch (const UnsupportedSaveIndexVersion&) { throw std::logic_error("Misidentified malformed index as old"); }
        catch (const std::runtime_error&) { continue; }
        throw std::logic_error("Accepted a malformed index");
    }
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
    const auto escaped = temp.inspect(name, R"(005 {"R\"{,}","Mo\144el","\x44eck",17,3,12,1,29,2,4,0,2,1})"
                                           R"({"O\\pp","Other","\104eck",9,1,8,2,7,3,0.25})");
    if (escaped.at("human").at("name") != "R\"{,}" || escaped.at("human").at("character") != "Model" ||
        escaped.at("human").at("board") != "Deck" || escaped.at("cpu_players").at(0).at("name") != "O\\pp" ||
        escaped.at("cpu_players").at(0).at("board") != "Deck")
        throw std::logic_error("Misread escaped championship rider or equipment");
    for (auto suffix : {"NaN}", "inf}", "1e200}", "}", "0.1,}", "0.1} extra"})
        temp.reject(name, human + "{" + cpu + suffix);
    temp.reject(name, human);
    temp.reject(name, "005 {}{}");
    temp.reject(name, R"(005 {"R","M","D",17,4,1,1,2,3,1,2,3,4}{})");
    temp.reject(name, R"(005 {"R","M","D",17,1,1,1,2,3,1,-2,3,4}{})");
    temp.reject(name, R"(005 {"R","M","D",17,1,1,1,2,3,1,4294967296,3,4}{})");
}

void windows_whitespace(const Directory& temp) {
    constexpr auto name = "Savegame_17.sav";
    constexpr auto text = "005\v{\r\n\t\"Ren\xe9\",\"Model\",\"Deck\",\v-17,+3,\f12,1,29,2,4,+4294967295,2,1\r\n}\r\n"
                          "{\r\n\t\"Zo\\353\",\"Other\",\"Deck\",9,1,8,2,7,3,+2.5e-1\r\n}\r\n";
    const auto save = temp.inspect(name, text);
    const auto& human = save.at("human");
    const auto& cpu = save.at("cpu_players").at(0);
    if (human.at("name") != "René" || human.at("championship") != json{{"points", -17}, {"club", 3}, {"races", 4}} ||
        human.at("additional_counter") != 4294967295u || cpu.at("name") != "Zoë" || cpu.at("rating") != 0.25)
        throw std::logic_error("Changed formatted Windows save fields");

    temp.reject(name, text, SaveLiteralMode::LegacyNative);
    temp.reject(name, "005 {\r\n\t\"Ren\xe9\",\"Model\",\"Deck\",17,+-3,12,1,29,2,4,0,2,1\r\n}\r\n{}\r\n");
    temp.reject(name, "005 {\r\n\t\"Ren\xe9\",\"Model\",\"Deck\",17,3,12,1,29,2,4,0,2,1\r\n}\r\n"
                      "{\r\n\t\"Racer\",\"Other\",\"Deck\",9,1,8,2,7,3,2e+\r\n}\r\n");
    temp.reject("arcade_player.txt", "\v\"Racer\"");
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
    for (const auto file : {"available_boards.txt", "available_levels.txt"}) {
        if (temp.inspect(file, R"({"B\x6Fard",1})").at("entries").at(0).at("id") != "Board")
            throw std::logic_error("Misread quoted availability ID");
    }
}

void literal_limits(const Directory& temp) {
    constexpr auto file = "arcade_player.txt";
    if (temp.inspect(file, R"("Short\41")").at("name") != "Short!" ||
        temp.inspect(file, R"("\448 \1017 \x4AB \xeB \377 \777")").at("name") != "$8 A7 JB ë ÿ ÿ" ||
        temp.inspect(file, R"("Quote\'\?\\")").at("name") != "Quote'?\\")
        throw std::logic_error("Consumed a numeric terminator or changed a decoded byte");

    for (const auto invalid : {R"("Bad\a")", R"("Bad\b")", R"("Bad\f")", R"("Bad\n")", R"("Bad\r")",
                               R"("Bad\t")", R"("Bad\v")", R"("Bad\0")", R"("Bad\177")", R"("Bad\400")",
                               R"("Bad\x")", R"("Bad\xG")", R"("Bad\xF")", R"("Bad\x001")",
                               R"("Bad\)", R"("Bad\")", R"("Bad\41)", R"("Bad\x4)", R"("Bad\x41)"})
        temp.reject(file, invalid);
    temp.reject(file, std::string("\"Name\0\"", 7));
}
} // namespace

int main() {
    try {
        Directory temp;
        profiles(temp);
        windows_index(temp);
        championship(temp);
        windows_whitespace(temp);
        settings(temp);
        literal_limits(temp);
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
