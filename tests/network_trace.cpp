#include "network_trace.hpp"
#include "workspace.hpp"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using namespace boarder;
namespace fs = std::filesystem;

void require(bool valid, const char* message) {
    if (!valid) throw std::logic_error(message);
}

void rejects(auto action, const char* message) {
    try { action(); } catch (const std::runtime_error&) { return; }
    throw std::logic_error(message);
}

constexpr std::string_view signature = "BZRACE1\n";
constexpr std::uint32_t initial = 0xa5010023, first_checksum = 0x412300f0, last_checksum = 0xe284ff17;
const LobbyState lobby{
    {"Boarder Zone", "data/levels/village/tracks/easy/resource_config.txt", "night", 8, 1, 800},
    {{{"Host", "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt"}, true, 5},
     {{"Zoë", "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt", true}, true, 3},
     {{"Guest", "data/characters/akiko/plrcnf.txt", "data/boards/board_1/boardcnf.txt"}, true, 1}},
    2, 4, 2};

constexpr RiderInput stick{{.cant = true, .jump = true, .stick = StickAxes{-32768, 32767}}};
constexpr RiderInput mouse{{.jump = true, .mouse = MouseAxes{1023, 257}}, true};
constexpr FieldTick first{0, 0, {stick, mouse, RiderInput{{.left = true, .forward = true}}}};
constexpr FieldTick disconnected{1, 0b100, {stick, mouse}};

// Assemble the outer file framing independently of the trace codec.
std::string frame(std::string_view payload) {
    return std::string{static_cast<char>(payload.size() >> 8), static_cast<char>(payload.size() & 0xff)} +
           std::string(payload);
}

std::string packet(const RaceMessage& message) { return frame(encode_message(message)); }
std::string header(const LobbyState& state = lobby) {
    return std::string(signature) + packet(state) + packet(RaceLoaded{initial});
}
std::string step(const FieldTick& field, std::uint32_t checksum) {
    return packet(field) + packet(StateCheck{field.tick + 1, checksum});
}

void write_bytes(const fs::path& path, std::string_view bytes) {
    std::ofstream output(path, std::ios::binary);
    output.write(bytes.data(), bytes.size());
    output.close();
    require(output.good(), "Cannot write trace fixture");
}

std::string read_bytes(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    require(input.good(), "Trace file is missing");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void read_step(NetworkTraceReader& reader, const FieldTick& expected, std::uint32_t checksum) {
    const auto tick = reader.next();
    require(tick && tick->field.tick == expected.tick && tick->field.disconnected == expected.disconnected &&
            tick->field.inputs == expected.inputs && tick->checksum == checksum,
            "Trace changed the tick, disconnect mask, rider inputs or state checksum");
}

void reader_cases(const fs::path& path) {
    const auto starting = header();
    const auto playing = starting + step(first, first_checksum);
    const auto ended = playing + step(disconnected, last_checksum);
    write_bytes(path, ended + packet(RaceDone{2, last_checksum}));
    {
        NetworkTraceReader reader(path);
        const auto& state = reader.lobby();
        require(state.rules == lobby.rules && state.seats == lobby.seats && state.local_lane == lobby.local_lane &&
                state.revision == lobby.revision && state.completed_rounds == lobby.completed_rounds &&
                reader.initial_checksum() == initial, "Trace lost the guest perspective, lobby or initial checksum");
        require(!reader.confirmed(), "Unread results confirmed the trace");
        read_step(reader, first, first_checksum);
        read_step(reader, disconnected, last_checksum);
        require(!reader.confirmed() && !reader.next() && reader.confirmed(), "Results did not confirm the trace");
    }
    for (const auto* prefix : {&starting, &playing, &ended}) {
        write_bytes(path, *prefix);
        NetworkTraceReader reader(path);
        if (prefix != &starting) read_step(reader, first, first_checksum);
        if (prefix == &ended) read_step(reader, disconnected, last_checksum);
        require(!reader.next() && !reader.confirmed(), "A clean interrupted capture was malformed or confirmed");
    }
}

void malformed_cases(const fs::path& path) {
    const auto bad = [&](std::string_view bytes, const char* message) {
        write_bytes(path, bytes);
        rejects([&] {
            NetworkTraceReader reader(path);
            while (reader.next()) {}
        }, message);
    };
    const auto starting = header();
    const auto input = packet(first);
    const auto state = packet(StateCheck{1, first_checksum});
    const auto playing = starting + input + state;
    const auto ended = playing + step(disconnected, last_checksum);
    const auto result = packet(RaceDone{2, last_checksum});

    bad("BZRACE", "Accepted a truncated trace signature");
    bad("BZRACE2\n" + starting.substr(signature.size()), "Accepted an unknown trace version");
    auto wrong_version = encode_message(lobby);
    wrong_version.front() = '\0';
    bad(std::string(signature) + frame(wrong_version) + packet(RaceLoaded{initial}),
        "Accepted a payload from an unknown race protocol version");
    bad(std::string(signature) + packet(lobby), "Accepted a missing load checksum");
    bad(std::string(signature) + packet(lobby) + packet(RaceStart{}), "Accepted the wrong header message");
    auto solo = lobby;
    solo.seats.resize(1);
    solo.local_lane = 0;
    bad(header(solo), "Accepted a trace with a single racer");

    bad(starting + '\0', "Accepted a partial frame length at a clean boundary");
    bad(starting + std::string("\0\0", 2), "Accepted a zero-length frame");
    bad(starting + std::string("\x10\x01", 2), "Accepted an oversized frame");
    bad(starting + input.substr(0, input.size() - 1), "Accepted a truncated input payload");
    bad(starting + input, "Accepted an input without its checksum");
    bad(starting + input + state.substr(0, state.size() - 1), "Accepted a truncated checksum payload");
    bad(ended + result.substr(0, result.size() - 1), "Accepted a truncated result payload");
    bad(starting + input + packet(StateCheck{0, first_checksum}), "Accepted a stale post-step tick");
    bad(starting + input + result, "Accepted a result in place of a post-step checksum");
    bad(playing + step(first, first_checksum), "Accepted a restarted input sequence in a single trace");
    bad(playing + packet(lobby), "Accepted a second lobby within the same trace");

    auto invalid = first;
    invalid.disconnected = 1;
    bad(starting + step(invalid, first_checksum), "Accepted a disconnected host");
    invalid.disconnected = 0b1000;
    bad(starting + step(invalid, first_checksum), "Accepted a disconnect for an unoccupied seat");
    invalid.disconnected = 0;
    invalid.inputs[3].keys.stick = StickAxes{0, 0};
    bad(starting + step(invalid, first_checksum), "Accepted non-neutral input beyond the actual seats");
    bad(ended + step(FieldTick{2}, first_checksum), "Accepted a restarted disconnect mask");

    bad(ended + packet(RaceDone{1, last_checksum}), "Accepted a result for the wrong tick");
    bad(ended + packet(RaceDone{2, first_checksum}), "Accepted a result with the wrong checksum");
    bad(ended + result + result, "Accepted duplicate results");
    bad(ended + result + '\0', "Accepted trailing bytes after results");
}

void writer_cases(const fs::path& folder) {
    const auto finished = folder / "finished.bzrace";
    {
        NetworkTraceWriter writer(finished, lobby, initial);
        writer.record(first, first_checksum);
        writer.record(disconnected, last_checksum);
        writer.finish();
    }
    const auto expected = header() + step(first, first_checksum) + step(disconnected, last_checksum);
    const auto confirmed = expected + packet(RaceDone{2, last_checksum});
    require(read_bytes(finished) == confirmed, "Writer did not produce the specified confirmed trace bytes");
    rejects([&] { NetworkTraceWriter writer(finished, lobby, 0); }, "Overwrote an existing trace");
    require(read_bytes(finished) == confirmed, "Rejected overwrite changed the existing trace");

    const auto interrupted = folder / "interrupted.bzrace";
    {
        NetworkTraceWriter writer(interrupted, lobby, initial);
        writer.record(first, first_checksum);
        writer.record(disconnected, last_checksum);
        rejects([&] { writer.record(FieldTick{2}, 0); }, "Writer accepted a restarted disconnect mask");
    }
    require(read_bytes(interrupted) == expected, "Writer did not preserve the unconfirmed prefix after rejection");
}
} // namespace

int main() try {
    Workspace temporary(fs::temp_directory_path() / "boarderzone-network-trace");
    const auto fixture = temporary.root / "fixture.bzrace";
    reader_cases(fixture);
    malformed_cases(fixture);
    writer_cases(temporary.root);
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
