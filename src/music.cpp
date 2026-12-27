#include "music.hpp"
#include "installation.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>

namespace boarder {
namespace {
// HMG_Sound uses the separately truncated terms of the IMA difference,
// not a single multiply and shift. The distinction matters even at step 7.
constexpr auto differences = [] {
    constexpr int steps[] = {
        7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34,
        37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
        157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494,
        544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552,
        1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,
        4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
        12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
    };
    std::array<std::array<int, 16>, std::size(steps)> table{};
    for (std::size_t i = 0; i < table.size(); ++i) {
        const int step = steps[i];
        for (int code = 0; code < 8; ++code) {
            int delta = step >> 3;
            if (code & 1) delta += step >> 2;
            if (code & 2) delta += step >> 1;
            if (code & 4) delta += step;
            table[i][code] = delta;
            table[i][code + 8] = -delta;
        }
    }
    return table;
}();

struct Channel {
    int predictor;
    int index;

    explicit Channel(const std::uint8_t* state)
        : predictor(static_cast<std::int16_t>(state[0] | (state[1] << 8))), index(state[2]) {
        if (index > 88) throw std::runtime_error("invalid ADP step index");
    }

    std::int16_t decode(int code, int underflow) {
        constexpr int adjustment[] = {-1, -1, -1, -1, 2, 4, 6, 8};
        predictor += differences[index][code];
        if (predictor > 32767) predictor = 32767;
        if (predictor < -32768) predictor = underflow;
        index = std::clamp(index + adjustment[code & 7], 0, 88);
        return static_cast<std::int16_t>(predictor);
    }
};

int sample_rate(const std::filesystem::path& path) {
    // No rate in the stream. BoarderZ opens the menu at half the default
    // rate of the stereo songs in Supreme_Game's Music configuration.
    auto name = path.filename().string();
    for (char& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return name == "menu.adp" ? 22050 : 44100;
}

} // namespace

bool ride_music_enabled(const Installation& game) {
    const auto config = game.files().find("data/sound_config.txt");
    if (config == game.files().end()) return true;
    // G 10107750 binds enable_music separately from enable_sound_system.
    const auto enabled = number(read_settings(config->second), "enable_music", 1);
    if (enabled != 0 && enabled != 1) throw std::runtime_error("Invalid music flag: enable_music");
    return enabled == 1;
}

MusicTrack::MusicTrack(const std::filesystem::path& path, int rate_override)
    : rate(rate_override ? rate_override : sample_rate(path)),
      size_(std::filesystem::file_size(path)), remaining_(size_), input_(path, std::ios::binary) {
    if (!input_) throw std::runtime_error("cannot open music: " + path.string());
    if (!size_ || size_ > 16 * 1024 * 1024) throw std::runtime_error("empty or oversized ADP file");
    const auto tail = size_ % block_size;
    if (tail && tail <= header_size) throw std::runtime_error("incomplete ADP block");
}

void MusicTrack::rewind() {
    input_.seekg(0);
    if (!input_) throw std::runtime_error("cannot rewind ADP file");
    remaining_ = size_;
}

std::span<const std::int16_t> MusicTrack::next() {
    if (!remaining_) return {};
    // The final block still declares 1024 bytes. Only decode bytes on disk.
    std::uint8_t data[block_size];
    const auto bytes = std::min<std::uintmax_t>(remaining_, block_size);
    if (!input_.read(reinterpret_cast<char*>(data), static_cast<std::streamsize>(bytes)))
        throw std::runtime_error("cannot read ADP block");
    remaining_ -= bytes;
    if (data[0] != 0x17 || data[1] != 0x42 || (data[2] | (data[3] << 8)) != block_size || data[5] != 6)
        throw std::runtime_error("invalid ADP stereo block header");
    std::uint8_t sum = 0;
    for (std::size_t i = 0; i < header_size; ++i) if (i != 4) sum += data[i];
    if (sum != data[4]) throw std::runtime_error("ADP header checksum mismatch");

    Channel left(data + 6), right(data + 9);
    auto* out = pcm_.data();
    for (std::size_t i = header_size; i < bytes; ++i) {
        // The original stereo routine treats negative overflow differently
        // on the left. Exactly -32768 is representable on both channels.
        *out++ = left.decode(data[i] >> 4, -32767);
        *out++ = right.decode(data[i] & 15, -32768);
    }
    return {pcm_.data(), out};
}

nlohmann::json inspect_music(const std::filesystem::path& path) {
    MusicTrack track(path);
    const int rate = track.rate;
    auto samples = track.next();
    const std::array first{samples[0], samples[1]};
    std::array<std::int16_t, 2> last;
    std::int16_t minimum = 32767, maximum = -32768;
    std::size_t frames = 0, blocks = 0;
    do {
        const auto [low, high] = std::minmax_element(samples.begin(), samples.end());
        minimum = std::min(minimum, *low);
        maximum = std::max(maximum, *high);
        last = {samples[samples.size() - 2], samples.back()};
        frames += samples.size() / MusicTrack::channels;
        ++blocks;
        samples = track.next();
    } while (!samples.empty());
    return {{"format", "adp"}, {"encoding", "IMA ADPCM"}, {"sample_rate", rate}, {"channels", MusicTrack::channels},
            {"blocks", blocks}, {"frames", frames}, {"duration_seconds", static_cast<double>(frames) / rate},
            {"pcm16_range", {minimum, maximum}}, {"first_frame", first}, {"last_frame", last}};
}

} // namespace boarder
