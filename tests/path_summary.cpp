#include "path_summary.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <nlohmann/json.hpp>

namespace {
namespace fs = std::filesystem;
using boarder::inspect_path_summary;

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-summary-" + std::to_string(std::random_device{}()));
    Fixture() {
        if (!fs::create_directory(root)) throw std::runtime_error("Cannot create summary fixture");
    }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

void invalid(const fs::path& file, const std::string& reason) {
    try {
        inspect_path_summary(file);
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("Accepted " + reason);
}

void route(const fs::path& file) {
    std::ofstream out(file, std::ios::binary);
    constexpr char point[16]{1};
    out.write(point, sizeof point);
}

void inspect(const fs::path& root) {
    const auto summary = root / "Summary.lst";
    const auto first = root / "aI_pATH_0.DAT";
    const auto second = root / "AI_Path_1.dat";
    std::ofstream(root / "Replay_0.dat") << "not a route";
    std::ofstream(summary) << "";
    const auto empty = inspect_path_summary(summary);
    if (empty.at("records") != 0 || !empty.at("paths").is_array() || !empty.at("paths").empty())
        throw std::runtime_error("Empty summary produced a phantom route");
    std::ofstream(summary) << "0\t123.5\t9\r\n";
    invalid(summary, "a replay as a substitute for a missing AI path");
    route(second);
    invalid(summary, "paths starting at one");
    route(first);
    const auto partial = inspect_path_summary(summary);
    const auto& rows = partial.at("paths");
    if (partial.at("records") != 1 || rows.size() != 2 || rows[0].at("number") != 0 ||
        rows[0].at("file") != first.filename().string() || rows[0].at("samples") != 1 ||
        rows[0].at("seconds") != 123.5 || rows[0].at("teleports") != 9 || !rows[0].at("recorded").get<bool>() ||
        rows[1].at("recorded").get<bool>() || rows[1].at("seconds") != 600 || rows[1].at("teleports") != 0)
        throw std::runtime_error("Incorrect sibling, statistics, or default for missing row");
    std::ofstream(summary) << "0 600 0\n1\t99.125\t0";
    const auto complete = inspect_path_summary(summary);
    if (complete.at("records") != 2 || !complete.at("paths")[0].at("recorded").get<bool>() ||
        complete.at("paths")[1].at("seconds") != 99.125)
        throw std::runtime_error("Discarded a stored default or final unterminated row");

    for (const char* bad : {"0 1", "0 1 0 5", "0 1 0\n0 2 3", "1 2 3", "-1 1 1", "0 0 0", "0 -1 1",
                            "0 nan 1", "0 inf 1", "0 1e80 1", "0 1+1 2", "0 1 -1", "0 1 2147483648",
                            "0 1 2\n1 2 3\n2 3 4"}) {
        std::ofstream(summary) << bad;
        invalid(summary, std::string("invalid statistics: ") + bad);
    }
    fs::resize_file(summary, 1024 * 1024);
    invalid(summary, "oversized summary");
    std::ofstream(summary) << "0 123 1\n1 110 0\n";
    const auto duplicate = root / "AI_Path_0.dat";
    route(duplicate);
    invalid(summary, "ambiguous case-insensitive path");
    fs::remove(duplicate);
    fs::remove(second);
    fs::create_symlink(first, second);
    invalid(summary, "symlink in place of a numbered sibling");
    fs::remove(second);
    std::ofstream(second) << "truncated";
    invalid(summary, "unreadable referenced trajectory");
    // A structurally valid one-sample replay v5 must not be treated as an AI path.
    std::ofstream replay(second, std::ios::binary);
    constexpr char recording[24 + 2 + 2 * 109]{5,0,0,0, 1,0,0,0, 2,0,0,0, 1,0,0,0, 0,0,0,0, 4,0,0,0, 'a'};
    replay.write(recording, sizeof recording);
    replay.close();
    invalid(summary, "replay masquerading as an AI path");
    route(second);
    const auto oversized = root / "AI_Path_42949672960000000000.dat";
    route(oversized);
    invalid(summary, "overflowing path number");
    fs::remove(oversized);
    const auto link = root / "list.lst";
    fs::create_symlink(summary, link);
    invalid(link, "symlink in place of summary");
}
} // namespace

int main() try {
    Fixture fixture;
    inspect(fixture.root);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
