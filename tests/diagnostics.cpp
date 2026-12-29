#include "diagnostics.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void require(bool condition, const char* error) {
    if (!condition) throw std::runtime_error(error);
}

void check_installation_input(const fs::path& root) {
    const auto uninstalled = root / "uninstalled";
    const auto absent = self_test(uninstalled, {.audio = true});
    require(absent.at("status") == "BLOCKED" && absent.at("installation").contains("reason"),
            "Missing installation did not explain why testing is blocked");
    require(absent.at("characters").at("selection") == "NOT TESTED" &&
                absent.at("physics").at("original_motion_trace") == "NOT TESTED" &&
                absent.at("native_checks").at("gate_audio").at("status") == "BLOCKED" &&
                absent.at("native_checks").at("loopback_race").at("status") == "NOT TESTED",
            "Missing installation obscures untested and explicitly requested checks");

    std::ofstream(uninstalled) << "not a directory\n";
    const auto invalid = self_test(uninstalled, {});
    require(invalid.at("status") == "FAIL" && invalid.at("failed_tests").at(0).at("test") == "installation" &&
                !invalid.at("failed_tests").at(0).at("error").get_ref<const std::string&>().empty(),
            "Invalid installation input was not reported as a failure");
}

void check_resource_failure(const fs::path& root) {
    constexpr auto course = "data/levels/village/tracks/easy/resource_config.txt";
    const auto config = root / course;
    fs::create_directories(config.parent_path());
    std::ofstream(config) << "terrain = 1;\n";

    const auto result = self_test(root, {.loopback = true, .gameplay = true, .motion_trace = root / "trace.jsonl"});
    require(result.at("status") == "FAIL" && result.at("resources").at("status") == "FAIL",
            "Malformed resource did not fail the scan");
    require(std::ranges::any_of(result.at("failed_tests"), [&](const auto& entry) {
                return entry.is_object() && entry.contains("path") && entry.at("path") == course;
            }), "Malformed resource was not identified by path");
    const auto& native = result.at("native_checks");
    require(native.at("arcade").at("status") == "BLOCKED" && native.at("big_air").at("status") == "BLOCKED" &&
                native.at("loopback_race").at("status") == "BLOCKED" &&
                native.at("gate_audio").at("status") == "NOT TESTED",
            "Failed resource scan lost the dependent probe statuses");
    require(result.at("characters").at("selection") == "BLOCKED" &&
                result.at("boards").at("selection") == "BLOCKED" &&
                result.at("physics").at("collision_response") == "BLOCKED" &&
                result.at("physics").at("original_motion_trace") == "BLOCKED",
            "A broken installation cannot satisfy the requested equipment, impact or reference checks");
    for (const auto* check : {"equipment", "impact", "practice", "halfpipe", "championship", "motion"})
        require(native.at(check).at("status") == "BLOCKED",
                "Unavailable game data must block requested gameplay checks");
}
} // namespace

int main() {
    try {
        const Workspace fixture(fs::temp_directory_path() / "boarderzone-diagnostics");
        check_installation_input(fixture.root);
        check_resource_failure(fixture.root / "game");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
