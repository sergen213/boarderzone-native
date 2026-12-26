#include "font_data.hpp"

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
                      "32 {height=2;};", "32 {width=-1;};", "32 {width=nan;};", "32 {width=4.5px;};",
                      "-1 {width=8;};", "256 {width=8;};", "4294967296 {width=8;};", "9z {width=8;};"})
        temp.reject("frnk.chs", text);
}
} // namespace

int main() {
    try {
        const Directory temp;
        descriptor(temp);
        widths(temp);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
