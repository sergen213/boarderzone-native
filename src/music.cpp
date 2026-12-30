#include "music.hpp"
#include "installation.hpp"
#include "world_config.hpp"

#include <algorithm>
#include <array>
#include <cmath>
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

float music_stream_gain(float volume, float master) {
    // Both HMG_Sound builds multiply by the stream master before truncating.
    return static_cast<float>(std::trunc(double(master) * volume * 64)) / 64.f;
}

float menu_music_gain(double elapsed_seconds, float master) {
    // Both hosts fade to 0.2 over two seconds, then pass the volume as a float.
    const auto volume = static_cast<float>(std::min(.2, elapsed_seconds / 2 * .2));
    return music_stream_gain(volume, master);
}

MusicTrack::MusicTrack(const std::filesystem::path& path, int rate_override, AdpLayout layout)
    : rate(rate_override ? rate_override : sample_rate(path)), channels(static_cast<int>(layout)),
      size_(std::filesystem::file_size(path)), remaining_(size_), input_(path, std::ios::binary) {
    if (!input_) throw std::runtime_error("cannot open music: " + path.string());
    if (!size_ || size_ > 16 * 1024 * 1024) throw std::runtime_error("empty or oversized ADP file");
    if (size_ <= header_size()) throw std::runtime_error("incomplete ADP block");
}

void MusicTrack::rewind() {
    input_.seekg(0);
    if (!input_) throw std::runtime_error("cannot rewind ADP file");
    remaining_ = size_;
    blocks_read_ = 0;
    payload_remaining_ = 0;
    resume_at_second_block_ = false;
}

void MusicTrack::wrap_stream() {
    // HMG_Sound rewinds the compressed input, not the pending IMA payload.
    // Only carry across a known boundary: don't search arbitrary bytes for
    // a plausible header if the first block is short or the carry exceeds it.
    const auto pending = payload_remaining_;
    const bool carry = channels == 2 && !remaining_ && pending &&
                       pending <= first_block_length_ && first_block_length_ < size_;
    rewind();
    if (carry) {
        payload_remaining_ = pending;
        resume_at_second_block_ = true;
    }
}

void MusicTrack::Channel::reset(const std::uint8_t* state) {
    predictor = static_cast<std::int16_t>(state[0] | (state[1] << 8));
    index = state[2];
    if (index > 88) throw std::runtime_error("invalid ADP step index");
}

std::int16_t MusicTrack::Channel::decode(int code, int underflow) {
    constexpr int adjustment[] = {-1, -1, -1, -1, 2, 4, 6, 8};
    predictor += differences[index][code];
    if (predictor > 32767) predictor = 32767;
    if (predictor < -32768) predictor = underflow;
    index = std::clamp(index + adjustment[code & 7], 0, 88);
    return static_cast<std::int16_t>(predictor);
}

void MusicTrack::start_block() {
    if (resume_at_second_block_) {
        // The prefix, including its header, was consumed as encoded samples.
        // Resume strict header parsing at the boundary validated on pass one.
        input_.seekg(static_cast<std::streamoff>(first_block_length_));
        if (!input_) throw std::runtime_error("cannot seek to next ADP block");
        remaining_ = size_ - first_block_length_;
        resume_at_second_block_ = false;
    }
    const auto header = header_size();
    if (remaining_ <= header) throw std::runtime_error("incomplete ADP block");
    std::uint8_t data[stereo_header_size];
    if (!input_.read(reinterpret_cast<char*>(data), static_cast<std::streamsize>(header)))
        throw std::runtime_error("cannot read ADP header");
    const std::size_t length = data[2] | (data[3] << 8);
    if (data[0] != 0x17 || data[1] != 0x42 || length <= header || (channels == 2 && data[5] != 6))
        throw std::runtime_error(channels == 2 ? "invalid ADP stereo block header" : "invalid ADP mono block header");
    std::uint8_t sum = 0;
    for (std::size_t i = 0; i < header; ++i) if (i != 4) sum += data[i];
    if (sum != data[4]) throw std::runtime_error("ADP header checksum mismatch");

    left_.reset(data + 6);
    if (channels == 2) right_.reset(data + 9);
    if (remaining_ == size_) first_block_length_ = length;
    remaining_ -= header;
    // HMG_Sound 10012dc4: the declared length includes the header. Keep
    // any unfulfilled payload at EOF, but never decode past physical input.
    payload_remaining_ = length - header;
    ++blocks_read_;
}

std::span<const std::int16_t> MusicTrack::next() {
    std::uint8_t data[refill_bytes];
    auto* out = pcm_.data();
    std::size_t space = refill_bytes;
    auto& low_nibble = channels == 1 ? left_ : right_;
    while (remaining_ && space) {
        if (!payload_remaining_) start_block();
        const auto bytes = std::min({payload_remaining_, space, static_cast<std::size_t>(remaining_)});
        if (!input_.read(reinterpret_cast<char*>(data), static_cast<std::streamsize>(bytes)))
            throw std::runtime_error("cannot read ADP block");
        remaining_ -= bytes;
        payload_remaining_ -= bytes;
        space -= bytes;
        for (std::size_t i = 0; i < bytes; ++i) {
            // Mono shares one predictor. Only strict negative overflow differs between the nibbles.
            *out++ = left_.decode(data[i] >> 4, -32767);
            *out++ = low_nibble.decode(data[i] & 15, -32768);
        }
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
    std::size_t frames = 0;
    do {
        const auto [low, high] = std::minmax_element(samples.begin(), samples.end());
        minimum = std::min(minimum, *low);
        maximum = std::max(maximum, *high);
        last = {samples[samples.size() - 2], samples.back()};
        frames += samples.size() / track.channels;
        samples = track.next();
    } while (!samples.empty());
    return {{"format", "adp"}, {"encoding", "IMA ADPCM"}, {"sample_rate", rate}, {"channels", track.channels},
            {"blocks", track.blocks_read()}, {"frames", frames}, {"duration_seconds", static_cast<double>(frames) / rate},
            {"pcm16_range", {minimum, maximum}}, {"first_frame", first}, {"last_frame", last}};
}

} // namespace boarder
