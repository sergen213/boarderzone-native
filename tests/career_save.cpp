#include "career.hpp"
#include "save_data.hpp"

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <nlohmann/json.hpp>

namespace {
namespace fs = std::filesystem;
using namespace boarder;

struct Directory {
    fs::path root;
    Directory() {
        auto pattern = (fs::temp_directory_path() / "boarder-career-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::runtime_error("Cannot create career fixture");
        root = pattern;
    }
    ~Directory() { std::error_code error; fs::remove_all(root, error); }

    fs::path write(std::string_view filename, std::string_view data) const {
        const auto file = root / filename;
        std::ofstream output(file, std::ios::binary);
        output << data;
        output.close();
        if (!output) throw std::logic_error("Cannot write career fixture");
        return file;
    }
};

void reject(auto action, const char* problem) {
    try { action(); }
    catch (const std::runtime_error&) { return; }
    throw std::logic_error(problem);
}

void progress(const Directory& dir) {
    constexpr auto filename = "Savegame_19.SAV";
    constexpr auto legacy = "005 {\r\n"
                            "\t\"Zo\xeb, Q\",\"Model\",\"Deck\",13,2,-8,3,23,1,2,4294967295,7,11\r\n"
                            "}\r\n{\r\n"
                            "\t\"One\",\"A\",\"Sk\xed\",7,3,11,1,1,2,0.25,\r\n"
                            "\t\"Two\",\"B\",\"C\",-2147483648,1,2147483647,2,0,3,1\r\n"
                            "}\r\n";
    auto career = read_career(dir.write(filename, legacy));
    if (career.human.name != "Zoë, Q" || career.completed != std::array<std::uint32_t, 4>{2, 4294967295u, 7, 11} ||
        career.human.standings[1] != ClubStanding{-8, 3} || career.opponents.at(0).board != "Skí" ||
        career.opponents.at(1).standings[2] != ClubStanding{0, 3} || encode_career(career) != legacy)
        throw std::logic_error("Changed legacy fields, counters or layout");

    career.human.standings[0].points += 10;
    ++career.completed[0];
    career.opponents[0].rating = 0.12345678f;
    career.opponents[1].rating = -0.0f;
    auto loaded = read_career(dir.write(filename, encode_career(career)));
    if (loaded != career || !std::signbit(loaded.opponents[1].rating))
        throw std::logic_error("Lost standings, counters or CPU rating precision");
    // The Windows writer uses signed points but four unsigned counters.
    // Adjacent float ratings must survive even when six digits would tie.
    career.human.standings[2].points = -2147483647;
    career.completed = {2147483648u, 2147483649u, 4294967294u, 4294967295u};
    career.opponents[0].rating = 1.0f;
    career.opponents[1].rating = std::nextafter(1.0f, 2.0f);
    const auto encoded = encode_career(career);
    if (encoded.find(",-2147483647,1,2147483648,2147483649,4294967294,4294967295\r\n}\r\n{\r\n") ==
            std::string::npos ||
        read_career(dir.write(filename, encoded)) != career)
        throw std::logic_error("Changed signed points, unsigned counters or adjacent CPU ratings");

    const auto slot = read_career(dir.write(filename, encode_career(career, CareerFormat::Windows005)));
    if (slot.opponents.at(0).rating != 1.f || slot.opponents.at(1).rating != 1.f ||
        slot.completed != career.completed || slot.human != career.human)
        throw std::logic_error("Windows rating precision changed the human record or adjacent CPU rating tie");

    // Observed in a US chooser Load / Save / Quit round trip. The first
    // midpoint would round down under ties-to-even.
    career.opponents[0].rating = .1953125f;
    career.opponents[1].rating = .2109375f;
    const auto ties = encode_career(career, CareerFormat::Windows005);
    if (!ties.contains(",0.195313,\r\n") || !ties.contains(",0.210938\r\n"))
        throw std::logic_error("Windows halfway CPU ratings did not round up");
    career.opponents[0].rating = .000012345678f;
    career.opponents[1].rating = std::nextafter(.1953125f, 0.f);
    const auto small = encode_career(career, CareerFormat::Windows005);
    if (!small.contains(",1.23457e-005,\r\n") || !small.contains(",0.195312\r\n"))
        throw std::logic_error("Windows exponent width or below-half rating changed");

    career.opponents.clear();
    if (read_career(dir.write(filename, encode_career(career))) != career)
        throw std::logic_error("An empty roster did not survive saving");

    career.human.name = R"(Zoë "Q",\)";
    career.human.character = R"(M\111)";
    if (read_career(dir.write(filename, encode_career(career))) != career)
        throw std::logic_error("Lost escaped text when rewriting a career");
    reject([&] { read_career(dir.write(filename, "005 {}{}")); }, "Accepted a missing human");
}

void windows_stream(const Directory& dir) {
    constexpr auto filename = "Savegame_4.sav";
    constexpr std::string_view formatted =
        "005 {\r\n\"Rider\",\"Model\",\"Deck\",+17,3,-12,1,29,2,4,+4294967295,2,1\r\n}\r\n"
        "{\r\n\"Rival\",\"Model\",\"Deck\",9,1,8,2,7,3,+1.25E-01\r\n}\r\n";
    const auto career = read_career(dir.write(filename, formatted));
    if (career.human.standings[0] != ClubStanding{17, 3} || career.completed[1] != 4294967295u ||
        career.opponents.at(0).rating != 0.125f)
        throw std::logic_error("Changed explicitly signed Windows numeric fields");

    const auto encoded = encode_career(career);
    const auto text_eof = dir.write(filename, encoded + "\x1a" "bytes outside the Windows text stream");
    if (read_career(text_eof) != career)
        throw std::logic_error("A DOS EOF marker hid a complete numbered save");
    reject([&] { read_legacy_native_career(text_eof); }, "Treated a native snapshot as a DOS text stream");

    auto malformed = std::string(formatted);
    malformed.insert(malformed.find("+1.25E") + 1, 1, '-');
    reject([&] { read_career(dir.write(filename, malformed)); }, "Accepted two signs on a CPU rating");
    malformed = encoded;
    malformed.insert(malformed.rfind('}'), 1, '\x1a');
    reject([&] { read_career(dir.write(filename, malformed)); }, "Read a closing brace past DOS EOF");

    auto old = encoded;
    old[2] = '4';
    reject([&] { read_career(dir.write(filename, old)); }, "Accepted a pre-005 numbered save");
    reject([&] { read_career(dir.root / "Savegame_5.sav"); }, "Recovered a missing slot as a valid save");
}

void profiles(const Directory& dir) {
    constexpr auto filename = "Saved_Players.txt";
    const auto index = encode_player_index({{2147483647, "../É, ÿ"}, {0, R"(A"\B)"}});
    if (index != "005 {\r\n\t\"2147483647\",\"../\xc9, \xff\",\r\n\t\"0\",\"A\\\"\\\\B\"\r\n}\r\n")
        throw std::logic_error("Changed slot order, name bytes or list punctuation");
    const auto file = dir.write(filename, index);
    const auto parsed = inspect_save_data(file);
    if (parsed.at("players").at(0).at("name") != "../É, ÿ" || parsed.at("players").at(1).at("slot") != 0 ||
        parsed.at("players").at(1).at("name") != R"(A"\B)")
        throw std::logic_error("Misinterpreted a player name as syntax, a path or a slot");
    reject([&] { read_career(file); }, "An index cannot be loaded as a career");
    if (!inspect_save_data(dir.write(filename, encode_player_index({}))).at("players").empty())
        throw std::logic_error("Empty index created a player");
    reject([] { encode_player_index({{-1, "X"}}); }, "Accepted a negative slot");
    reject([] { encode_player_index({{0, "A"}, {0, "B"}}); }, "Accepted a duplicate slot");

    const auto overhead = encode_player_index({{1, "X"}}).size() - 1;
    std::vector<std::pair<int, std::string>> slots{{1, std::string(save_byte_limit - overhead, 'x')}};
    const auto exact = inspect_save_data(dir.write(filename, encode_player_index(slots)));
    if (exact.at("players").at(0).at("name") != slots[0].second)
        throw std::logic_error("Truncated a name at the byte limit");
    slots[0].second += 'x';
    reject([&] { encode_player_index(slots); }, "Exceeded the reader's file size limit");
    slots[0].second.pop_back();
    slots[0].second.back() = '\\';
    reject([&] { encode_player_index(slots); }, "Ignored the size of a saved escape");
}

void invalid_states() {
    Career career;
    career.human = {"Rider", "Model", "Deck"};
    career.opponents.push_back({"Other", "M", "D"});
    const std::string invalid[] = {"", "A\nB", std::string("A\0B", 3), "\x7f", "\x80", "\xc0\xa2",
                                   "\xc2", "\xc3!", "\xc4\x80", "\xe2\x82\xac"};
    for (const auto& text : invalid) {
        career.opponents[0].character = text;
        reject([&] { encode_career(career); }, "Accepted an unrepresentable character field");
        reject([&] { encode_player_index({{1, text}}); }, "Accepted an unrepresentable player name");
    }
    career.opponents[0].character = "M";
    career.human.rating = 0.5f;
    reject([&] { encode_career(career); }, "Silently discarded a human rating");
    career.human.rating = 0;
    career.human.standings[2].club = 0;
    reject([&] { encode_career(career); }, "Accepted an invalid halfpipe club");
    career.human.standings[2].club = 1;
    for (float rating : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        career.opponents[0].rating = rating;
        reject([&] { encode_career(career); }, "Accepted a non-finite CPU rating");
    }
    career.opponents[0].rating = 1;
    career.opponents.resize(save_record_limit + 1, career.opponents[0]);
    reject([&] { encode_career(career); }, "Exceeded the reader's CPU list limit");
}
} // namespace

int main() {
    try {
        Directory dir;
        progress(dir);
        windows_stream(dir);
        profiles(dir);
        invalid_states();
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
