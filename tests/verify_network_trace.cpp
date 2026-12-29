#include "network_field.hpp"
#include "network_trace.hpp"
#include "workspace.hpp"
#include <array>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string_view>

namespace {
using namespace boarder;
using nlohmann::json;

constexpr unsigned guest_lane = 1, dropped_lane = 2, lanes = 3;
constexpr unsigned return_tick = 392, drop_tick = 505, round_ticks = 545;
constexpr std::uint8_t dropped_mask = 1u << dropped_lane;
// The return is included in the sample produced at 392 and delivered at 393.
constexpr unsigned return_delivery = return_tick + 1;
constexpr unsigned mismatch_tick = return_delivery + 1; // Post-step, not the input index.
constexpr std::uint32_t flipped_bit = 1u << 16;

void require(bool ok, const char* message) {
    if (!ok) throw std::logic_error(message);
}

LiveRide local_ride(const Installation& game, const LobbyState& lobby) {
    const auto& rider = lobby.seats.at(lobby.local_lane).rider;
    return LiveRide(game, lobby.rules.course, rider.player, rider.board, lobby.rules.weather,
                    false, RaceDistance::Full, rider.goofy);
}

FieldTick controls(unsigned tick) {
    FieldTick input{tick, tick >= drop_tick ? dropped_mask : std::uint8_t{0}};
    input.inputs[0].keys.forward = tick >= 350 && tick < 395;
    auto& guest = input.inputs[guest_lane];
    guest.keys.stick = tick >= 348 && tick < 388 ? StickAxes{-9000, -14000} : StickAxes{0, 0};
    guest.recover = tick == return_tick;
    if (!input.disconnected)
        input.inputs[dropped_lane].keys.mouse = tick >= 355 && tick < 420 ? MouseAxes{640, 350} : MouseAxes{};
    return input;
}

void reject_wrong_edition(const Installation& game, const fs::path& path, LobbyState lobby,
                          std::uint32_t initial) {
    lobby.rules.edition = lobby.rules.edition == "Boarder Zone" ? "Supreme Snowboarding" : "Boarder Zone";
    { NetworkTraceWriter wrong(path, lobby, initial); }
    try {
        verify_network_trace(game, path);
    } catch (const std::runtime_error& error) {
        require(std::string_view(error.what()).find("edition") != std::string_view::npos,
                "Wrong-edition recording was rejected for a different reason");
        return;
    }
    throw std::logic_error("Wrong-edition recording accepted");
}

void verify_round(const Installation& game) {
    constexpr auto board = "data/boards/board_1/boardcnf.txt";
    const LobbyState host{{game_edition(game), "data/levels/village/tracks/easy/resource_config.txt",
                           "night", lanes, 1, round_ticks},
                          {{{"Host", "data/characters/akiko/plrcnf.txt", board}, true},
                           {{"Goofy guest", "data/characters/keith/plrcnf.txt", board, true}, true},
                           {{"Departed guest", "data/characters/vincent/plrcnf.txt", board}, true}}, 0};
    auto guest = host;
    guest.local_lane = guest_lane;
    auto host_ride = local_ride(game, host);
    auto guest_ride = local_ride(game, guest);
    NetworkField host_field(game, host, host_ride), guest_field(game, guest, guest_ride);
    const auto initial = guest_field.checksum();
    require(initial == host_field.checksum() && guest_ride.frame().reversed && !host_ride.frame().reversed,
            "Local lane or goofy stance changed the initial peer state");
    std::array<glm::vec3, lanes> starts;
    for (unsigned lane = 0; lane < lanes; ++lane) starts[lane] = guest_field.rider(lane).frame().position;

    Workspace workspace(fs::temp_directory_path() / "bz-network-replay");
    const auto host_path = workspace.root / "host.bzrace";
    const auto guest_path = workspace.root / "guest.bzrace";
    const auto wrong_checksum_path = workspace.root / "wrong-checksum.bzrace";
    const auto interrupted_path = workspace.root / "unconfirmed.bzrace";
    auto& dropped = guest_field.rider(dropped_lane);
    glm::vec3 dropped_position{}, dropped_prediction{};
    unsigned resets_before_return = 0;
    std::uint32_t mismatch_checksum = 0;
    json mismatch_field;
    {
        NetworkTraceWriter host_trace(host_path, host, initial);
        NetworkTraceWriter guest_trace(guest_path, guest, initial);
        NetworkTraceWriter wrong_checksum(wrong_checksum_path, guest, initial);
        NetworkTraceWriter interrupted(interrupted_path, guest, initial);
        for (unsigned tick = 0; tick < round_ticks; ++tick) {
            require(!host_field.finished() && !guest_field.finished(), "Short round stopped before its time limit");
            if (tick == return_tick) {
                require(guest_ride.frame().released && guest_ride.frame().position != starts[guest_lane],
                        "Guest did not ride before returning to the track");
                resets_before_return = guest_field.snapshot(guest_lane).resets();
            }
            if (tick == drop_tick) {
                dropped_position = dropped.frame().position;
                dropped_prediction = guest_field.snapshot(dropped_lane).body().position;
                require(dropped_position != starts[dropped_lane], "Mouse rider did not move before disconnecting");
            }
            const auto input = controls(tick);
            guest_field.step(input);
            host_field.step(input);
            const auto checksum = guest_field.checksum();
            require(host_field.checksum() == checksum, "Host and guest motion differed during capture");
            const bool bad_tick = guest_field.tick() == mismatch_tick;
            if (bad_tick) {
                const auto& returned = guest_field.snapshot(guest_lane);
                require(returned.resets() > resets_before_return && !returned.ready(),
                        "Returning rider did not invalidate its remote motion pair");
                mismatch_checksum = checksum;
                mismatch_field = guest_field.report();
            }
            host_trace.record(input, checksum);
            guest_trace.record(input, checksum);
            wrong_checksum.record(input, bad_tick ? checksum ^ flipped_bit : checksum);
            interrupted.record(input, checksum);
        }
        require(host_field.finished() && guest_field.finished(), "Time limit did not close the field");
        host_trace.finish();
        guest_trace.finish();
        wrong_checksum.finish();
        // The last tick reached disk, but confirmation did not.
    }
    require(dropped.frame().tick == drop_tick && dropped.frame().position == dropped_position &&
            guest_field.snapshot(dropped_lane).body().position == dropped_prediction &&
            guest_ride.frame().tick == round_ticks && host_ride.frame().position != starts[0],
            "Disconnect did not freeze just the departed rider and its prediction");

    const auto report = verify_network_trace(game, guest_path);
    const auto& final_field = report.at("field");
    require(report.at("status") == "PASS" && report.at("ticks") == round_ticks &&
            report.at("confirmed") == true && report.at("finished") == true && report.at("local_lane") == guest_lane &&
            !report.contains("first_mismatch") && final_field == guest_field.report() && final_field == host_field.report(),
            "Confirmed guest replay did not reproduce the live peer reports and final motion");
    const auto& riders = final_field.at("riders");
    require(riders.size() == lanes && final_field.at("disconnected") == dropped_mask, "Replay lost a frozen grid seat");
    for (unsigned lane = 0; lane < lanes; ++lane) {
        const auto& row = riders.at(lane);
        const bool disconnected = lane == dropped_lane;
        require(row.at("lane") == lane && row.at("name") == guest.seats[lane].rider.name &&
                row.at("goofy") == (lane == guest_lane) && row.at("manual_recoveries") == (lane == guest_lane ? 1 : 0) &&
                row.at("disconnected") == disconnected && row.at("tick") == (disconnected ? drop_tick : round_ticks) &&
                row.at("status") == "dnf" && row.at("place").is_null() && row.at("points") == 0,
                "Replay altered rider identity, recovery, or DNF standings");
    }

    const auto bad = verify_network_trace(game, wrong_checksum_path);
    const auto& first = bad.at("first_mismatch");
    require(bad.at("status") == "FAIL" && bad.at("ticks") == mismatch_tick - 1 &&
            first.at("tick") == mismatch_tick && first.at("reason") == "post_tick_checksum" &&
            first.at("expected") == (mismatch_checksum ^ flipped_bit) && first.at("actual") == mismatch_checksum &&
            bad.at("field") == mismatch_field && bad.at("finished") == false,
            "Flipped checksum did not report the first divergent step and its actual rider state");

    const auto matched = compare_network_traces(host_path, guest_path);
    require(matched.at("status") == "PASS" && matched.at("ticks") == round_ticks &&
            !matched.contains("first_mismatch"), "Matching host and guest recordings did not compare cleanly");
    const auto compared = compare_network_traces(host_path, wrong_checksum_path);
    require(compared.at("status") == "FAIL" && compared.at("ticks") == mismatch_tick - 1 &&
            compared.at("first_mismatch").at("tick") == mismatch_tick &&
            compared.at("first_mismatch").at("reason") == "checksum", "Peer comparison did not find the flipped checksum");

    const auto partial = verify_network_trace(game, interrupted_path);
    require(partial.at("status") == "PARTIAL" && partial.at("ticks") == round_ticks &&
            partial.at("confirmed") == false && partial.at("finished") == true &&
            partial.at("field") == final_field && !partial.contains("first_mismatch"),
            "Unconfirmed recording was treated as success or lost a valid prefix");
    reject_wrong_edition(game, workspace.root / "wrong-edition.bzrace", guest, initial);
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) verify_round(boarder::Installation(argv[i]));
}
