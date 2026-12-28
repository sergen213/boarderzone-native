#include "font_data.hpp"
#include "installation.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <nlohmann/json.hpp>

namespace {
namespace fs = std::filesystem;
using boarder::inspect_font_data;
using boarder::is_font_data;
using nlohmann::json;

struct Directory {
    fs::path root;
    Directory() {
        auto pattern = (fs::temp_directory_path() / "boarder-font-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create font fixture");
        root = pattern;
    }
    ~Directory() { std::error_code error; fs::remove_all(root, error); }

    json inspect(std::string_view name, std::string_view text) const {
        const auto file = root / name;
        std::ofstream output(file, std::ios::binary);
        output << text;
        output.close();
        if (!output) throw std::logic_error("Failed to write synthetic font");
        return inspect_font_data(file);
    }
    void reject(std::string_view name, std::string_view text) const {
        try { inspect(name, text); }
        catch (const std::runtime_error&) { return; }
        throw std::logic_error("Accepted invalid font data in " + std::string(name));
    }
};

void descriptor(const Directory& temp) {
    for (auto name : {"guide.dat", "replay.dat", "replay_4.dat", "frnk.txt", "chil.mat", "other.chs",
                      "fonts/inci.dat", "../frnk.dat", "chil.chs.bak"}) {
        if (is_font_data(name)) throw std::logic_error("Misidentified a non-font file");
    }
    const std::string data = R"(
        default_height = 24; default_depth = 2; default_width = 16.5;
        default_base_x = -2; default_base_y = 27; default_base_z = 1;
        default_max_descent = 4; default_max_ascent = 19;
        default_ascent = 18; default_descent = 3;
        default_texture = "ChIL0065.TGA";
        default_material_file = "CHIL.mat"; default_object_file = "chil.txt";
    )";
    const auto report = temp.inspect("Chil.DAT", data);
    const auto& fields = report.at("defaults");
    if (report.at("font") != "chil" || fields.at("default_width") != 16.5 ||
        fields.at("default_height") != 24 || fields.at("default_base_x") != -2 ||
        fields.at("default_texture") != "ChIL0065.TGA" || fields.at("default_object_file") != "chil.txt" ||
        fields.at("default_material_file") != "CHIL.mat")
        throw std::logic_error("Lost font metrics or sibling references");
    temp.reject("Replay.dat", data);
    temp.reject("frnk.dat", data);
    temp.reject("chil.dat", data.substr(0, data.find("default_object_file")));
    temp.reject("chil.dat", data + std::string(65536, ' '));
    auto invalid = [&](std::string_view before, std::string_view after) {
        auto changed = data;
        changed.replace(data.find(before), before.size(), after);
        temp.reject("chil.dat", changed);
    };
    invalid("default_height", "default_width");
    invalid("default_depth", "unknown");
    for (auto value : {"0", "-1", "1e999", "NaN", "inf", "4x"}) invalid("16.5", value);
    for (auto path : {"../chil.txt", "sub\\chil.txt", "chil.hx", "chil.txt.bak"}) invalid("chil.txt", path);
    invalid("CHIL.mat", "../chil.mat");
    invalid("\"CHIL.mat\"", "chil.mat");
    for (auto code : {"0256", "-001", "0x40", "65"}) invalid("0065", code);
}

void widths(const Directory& temp) {
    const auto report = temp.inspect("INCI.Chs", "// sparse widths\r\n32 { width = 0; };\r\n255 {width=4.25;};");
    if (report.at("font") != "inci" || report.at("character_count") != 2 ||
        report.at("characters") != json::array({{{"code", 32}, {"width", 0}}, {{"code", 255}, {"width", 4.25}}}))
        throw std::logic_error("Lost zero-width or high-byte character");
    const std::string entry = "0 {width=8;};";
    temp.reject("inci.dat", entry);
    temp.reject("frnk.chs", entry + "00 {width=9;};");
    temp.reject("chil.chs", entry + '\0' + entry);
    for (auto text : {"", "32 {}", "32 = 2;", "32 {width=2;", "32 {width=2; width=3;};",
                      "32 {unknown=2;};", "32 {width=nan;};", "32 {width=4.5px;};",
                      "-1 {width=8;};", "256 {width=8;};", "4294967296 {width=8;};", "9z {width=8;};"})
        temp.reject("frnk.chs", text);
}

void advances() {
    const Directory temp;
    const auto folder = temp.root / "Data/Fonts/Frnk";
    fs::create_directories(folder);
    const auto table = folder / "frnk.chs";
    std::ofstream(table) << R"(
        0032 {width=0;};
        65 {width=7.9; base_x=2.75;};
        66 {height=19;};
        67 {width=-1; base_x=0;};
        68 {width=-0.5;};
        121 {width=11;};
        254 {width=6;};
    )";
    std::ofstream(folder / "Frnk0255.TGA") << "indexed";
    std::ofstream(folder / "Frnk0033.TGA") << "fallback";
    const boarder::Installation game(temp.root);
    const auto defaults = boarder::parse_settings("frnk.dat", R"(
        default_width=24.5; default_height=32; default_base_x=0;
        default_texture="Frnk0033.TGA";
    )");
    const boarder::FrnkFont font(game, defaults);
    if (font.advance(0) != 24.5f || font.advance(33) != 24.5f || font.advance(255) != 24.5f ||
        font.advance(121) != 11 || font.advance(254) != 6)
        throw std::logic_error("A sparse FRNK table did not preserve default advances");
    if (font.advance(32) != 0 || font.advance(65) != 9 || font.advance(66) != 24 ||
        font.advance(67) != 24 || font.advance(68) != 0)
        throw std::logic_error("Explicit glyph endpoints or inherited CHS components were rounded incorrectly");
    if (font.texture(game, 255) != "data/fonts/frnk/frnk0255.tga" ||
        font.texture(game, 65) != "data/fonts/frnk/frnk0033.tga")
        throw std::logic_error("Glyph texture resolution depended on the CHS override");
    const auto report = inspect_font_data(table);
    if (report.at("characters").at(3).at("width") != -1 || report.at("characters").at(2).contains("width"))
        throw std::logic_error("Standalone CHS inspection substituted unresolved defaults");

    const auto shifted = boarder::parse_settings("frnk.dat", R"(
        default_width=18.5; default_height=32; default_base_x=2.75;
        default_texture="Frnk0033.TGA";
    )");
    const boarder::FrnkFont offset(game, shifted);
    if (offset.advance(0) != 21.25f || offset.advance(66) != 23 || offset.advance(67) != 21 ||
        offset.advance(254) != 8)
        throw std::logic_error("Default outer endpoints were confused with the DAT cell width");

    std::ofstream(table) << "5 {width=8;}; 3 {width=15;}; 8 {width=9;};";
    const boarder::FrnkFont unordered(game, defaults);
    if (unordered.advance(5) != 8 || unordered.advance(3) != 24.5f || unordered.advance(8) != 24.5f)
        throw std::logic_error("CHS parsing jumped backwards instead of filling the remaining slots");

    std::ofstream(table) << R"(
        0000 {width=7.9; base_x=2.75; height=19.9; base_y=15.75;};
        65 {width=8; height=-1;};
        66 {height=11.75;};
        67 {base_y=9.5;};
    )";
    const auto custom = boarder::parse_settings("frnk.dat", R"(
        default_width=24.5; default_height=32.75; default_base_x=1.25; default_base_y=39.5;
        default_texture="Frnk0033.TGA";
    )");
    const boarder::FrnkFont vertical(game, custom);
    const auto& zero = vertical.outer_bounds(0);
    if (zero.left != -2 || zero.right != 7 || zero.top != -3 || zero.bottom != 19 || zero.height() != 22)
        throw std::logic_error("Explicit character zero used default bounds or converted base Y before its height");
    const auto& missing = vertical.outer_bounds(255);
    if (missing.left != -1.25f || missing.right != 24.5f ||
        missing.top != 6.75f || missing.bottom != 32.75f || missing.height() != 26)
        throw std::logic_error("Missing character did not keep all four fractional DAT endpoints");
    const auto& inherited = vertical.outer_bounds(65);
    if (inherited.top != 6 || inherited.bottom != 26 || inherited.height() != 20 ||
        vertical.outer_bounds(66).top != 6 || vertical.outer_bottom(66) != 11 ||
        vertical.outer_bounds(67).top != -16 || vertical.outer_bottom(67) != 26)
        throw std::logic_error("Partial vertical overrides did not inherit the appropriate DAT box components");
    if (vertical.texture(game, 0) != "data/fonts/frnk/frnk0033.tga")
        throw std::logic_error("Authored byte zero changed the menu's default texture fallback");
}
} // namespace

int main() {
    try {
        const Directory temp;
        descriptor(temp);
        widths(temp);
        advances();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
