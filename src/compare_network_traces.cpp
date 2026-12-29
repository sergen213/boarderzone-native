#include "network_trace.hpp"
#include <algorithm>
#include <bit>
#include <nlohmann/json.hpp>

namespace boarder {
namespace {
struct Difference {
    const char* reason;
    std::optional<unsigned> lane = std::nullopt;
};

std::optional<Difference> compare_lobbies(const LobbyState& left, const LobbyState& right) {
    if (left.rules != right.rules) return Difference{"rules"};
    if (left.revision != right.revision || left.completed_rounds != right.completed_rounds)
        return Difference{"round"};

    // Ready belongs to the waiting room, and local_lane is the recording peer's view.
    const auto common = std::min(left.seats.size(), right.seats.size());
    for (unsigned lane = 0; lane < common; ++lane) {
        const auto& a = left.seats[lane];
        const auto& b = right.seats[lane];
        if (a.rider != b.rider || a.points != b.points) return Difference{"roster", lane};
    }
    if (left.seats.size() != right.seats.size()) return Difference{"roster", static_cast<unsigned>(common)};
    return std::nullopt;
}

std::optional<Difference> compare_ticks(const NetworkTraceTick& left, const NetworkTraceTick& right,
                                        std::size_t lanes) {
    const auto mask = static_cast<unsigned>(left.field.disconnected ^ right.field.disconnected);
    if (mask) return Difference{"disconnect_mask", static_cast<unsigned>(std::countr_zero(mask))};
    for (unsigned lane = 0; lane < lanes; ++lane)
        if (left.field.inputs[lane] != right.field.inputs[lane]) return Difference{"input", lane};
    if (left.checksum != right.checksum) return Difference{"checksum"};
    return std::nullopt;
}

void validate_tail(NetworkTraceReader& trace) {
    while (trace.next()) {}
}

nlohmann::json mismatch(unsigned ticks, unsigned tick, Difference difference) {
    nlohmann::json first{{"tick", tick}, {"reason", difference.reason}};
    if (difference.lane) first["lane"] = *difference.lane;
    return {{"status", "FAIL"}, {"ticks", ticks}, {"first_mismatch", std::move(first)}};
}
} // namespace

nlohmann::json compare_network_traces(const fs::path& left_path, const fs::path& right_path) {
    NetworkTraceReader left(left_path), right(right_path);
    const auto fail = [&](unsigned ticks, unsigned tick, Difference difference) {
        // A divergence must not hide a truncated frame or an invalid footer later on.
        validate_tail(left);
        validate_tail(right);
        return mismatch(ticks, tick, difference);
    };
    if (const auto different = compare_lobbies(left.lobby(), right.lobby()))
        return fail(0, 0, *different);
    if (left.initial_checksum() != right.initial_checksum())
        return fail(0, 0, Difference{"initial_checksum"});

    unsigned ticks = 0;
    for (;;) {
        const auto a = left.next();
        const auto b = right.next();
        if (!a || !b) {
            if (a) validate_tail(left);
            if (b) validate_tail(right);
            // A completed shorter race contradicts the other trace's extra input.
            if ((a && right.confirmed()) || (b && left.confirmed()))
                return mismatch(ticks, ticks + 1, Difference{"length"});
            return {{"status", left.confirmed() && right.confirmed() ? "PASS" : "PARTIAL"}, {"ticks", ticks}};
        }
        if (const auto different = compare_ticks(*a, *b, left.lobby().seats.size()))
            return fail(ticks, ticks + 1, *different);
        ++ticks;
    }
}
} // namespace boarder
