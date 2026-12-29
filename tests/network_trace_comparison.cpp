#include "network_trace.hpp"
#include "workspace.hpp"
#include <fstream>
#include <initializer_list>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace {
using namespace boarder;
using nlohmann::json;

struct Traces {
    Workspace workspace{fs::temp_directory_path() / "boarder-network-trace-comparison"};
    unsigned count = 0;

    fs::path write(const LobbyState& lobby, std::initializer_list<NetworkTraceTick> records,
                   bool confirmed = true, std::uint32_t initial = 90) {
        const auto path = workspace.root / (std::to_string(count++) + ".bzrace");
        NetworkTraceWriter writer(path, lobby, initial);
        for (const auto& record : records) writer.record(record.field, record.checksum);
        if (confirmed) writer.finish();
        return path;
    }
};

void expect_status(const json& result, const char* status, unsigned ticks) {
    if (result.at("status") != status || result.at("ticks") != ticks || result.contains("first_mismatch"))
        throw std::logic_error("Unexpected network comparison result: " + result.dump());
}

void expect_mismatch(const json& result, unsigned tick, const char* reason, std::optional<unsigned> lane = {}) {
    const auto& first = result.at("first_mismatch");
    if (result.at("status") != "FAIL" || result.at("ticks") != (tick ? tick - 1 : 0) ||
        first.at("tick") != tick || first.at("reason") != reason ||
        (lane ? first.at("lane") != *lane : first.contains("lane")))
        throw std::logic_error("Unexpected first network mismatch: " + result.dump());
}
} // namespace

int main() {
    const LobbyState host{
        .rules = {"Boarder Zone", "data/levels/village/tracks/easy/resource_config.txt", "day", 4, 1, 10},
        .seats = {{{"Alex", "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt"}, true, 10},
                  {{"Zoë", "data/characters/keith/plrcnf.txt", "data/boards/board_2/boardcnf.txt"}, true, 6},
                  {{"Kim", "data/characters/mike/plrcnf.txt", "data/boards/board_3/boardcnf.txt", true}, true}},
        .local_lane = 0, .revision = 4, .completed_rounds = 1
    };
    auto guest = host;
    guest.local_lane = 1;
    guest.seats[0].ready = false;

    const NetworkTraceTick first{FieldTick{0}, 91};
    NetworkTraceTick second{FieldTick{1}, 92};
    second.field.inputs[0].keys.stick = StickAxes{-12288, 18};
    second.field.inputs[1].keys.mouse = MouseAxes{500, 502};
    const NetworkTraceTick third{FieldTick{2}, 93};
    Traces traces;
    const auto full = traces.write(host, {first, second});
    expect_status(compare_network_traces(full, traces.write(guest, {first, second})), "PASS", 2);

    const auto prefix = traces.write(guest, {first}, false);
    expect_status(compare_network_traces(full, prefix), "PARTIAL", 1);
    expect_status(compare_network_traces(prefix, full), "PARTIAL", 1);
    expect_status(compare_network_traces(full, traces.write(guest, {first, second}, false)), "PARTIAL", 2);
    expect_status(compare_network_traces(full, traces.write(guest, {}, false)), "PARTIAL", 0);
    expect_mismatch(compare_network_traces(full, traces.write(guest, {first})), 2, "length");
    expect_mismatch(compare_network_traces(full, traces.write(guest, {first, second, third}, false)), 3, "length");

    auto changed_lobby = guest;
    ++changed_lobby.rules.ticks;
    expect_mismatch(compare_network_traces(full, traces.write(changed_lobby, {first, second})), 0, "rules");
    changed_lobby = guest;
    ++changed_lobby.revision;
    expect_mismatch(compare_network_traces(full, traces.write(changed_lobby, {first, second})), 0, "round");
    changed_lobby = guest;
    ++changed_lobby.completed_rounds;
    expect_mismatch(compare_network_traces(full, traces.write(changed_lobby, {first, second})), 0, "round");
    changed_lobby = guest;
    changed_lobby.seats[1].rider.goofy = true;
    expect_mismatch(compare_network_traces(full, traces.write(changed_lobby, {first, second})), 0, "roster", 1);
    changed_lobby = guest;
    ++changed_lobby.seats[0].points;
    expect_mismatch(compare_network_traces(full, traces.write(changed_lobby, {first, second})), 0, "roster", 0);
    changed_lobby = guest;
    changed_lobby.seats.pop_back();
    expect_mismatch(compare_network_traces(full, traces.write(changed_lobby, {first, second})), 0, "roster", 2);
    expect_mismatch(compare_network_traces(full, traces.write(guest, {first, second}, true, 89)), 0, "initial_checksum");

    auto changed_tick = second;
    --changed_tick.field.inputs[0].keys.stick->x;
    ++changed_tick.checksum;
    expect_mismatch(compare_network_traces(full, traces.write(guest, {first, changed_tick})), 2, "input", 0);
    changed_tick.field.disconnected = 1u << 2;
    expect_mismatch(compare_network_traces(full, traces.write(guest, {first, changed_tick})), 2, "disconnect_mask", 2);
    changed_tick = second;
    ++changed_tick.field.inputs[1].keys.mouse->y;
    expect_mismatch(compare_network_traces(full, traces.write(guest, {first, changed_tick})), 2, "input", 1);
    changed_tick = second;
    ++changed_tick.checksum;
    expect_mismatch(compare_network_traces(full, traces.write(guest, {first, changed_tick})), 2, "checksum");

    const auto truncated = traces.write(guest, {first, changed_tick}, false);
    {
        std::ofstream tail(truncated, std::ios::binary | std::ios::app);
        if (!tail.put('\0')) throw std::logic_error("Cannot prepare truncated network trace");
    }
    try {
        (void)compare_network_traces(full, truncated);
    } catch (const std::runtime_error&) {
        return 0;
    }
    throw std::logic_error("A frame truncated after the first mismatch was accepted");
}
