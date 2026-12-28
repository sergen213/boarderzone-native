#include "movie_data.hpp"
#include "hms_colour.hpp"
#include "hms_lzss.hpp"
#include "hms_plane.hpp"
#include "installation.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>

namespace boarder {
namespace {
using nlohmann::json;
using Offset = std::uint64_t;

template<std::size_t N>
struct Header {
    unsigned char data[N];
    std::uint32_t u16(unsigned i) const { return data[i] | (data[i + 1] << 8); }
    std::uint32_t u32(unsigned i) const { return u16(i) | (u16(i + 2) << 16); }
    bool tag(unsigned i, std::string_view name) const {
        return std::string_view(reinterpret_cast<const char*>(data + i), 4) == name;
    }
};

class Movie {
    const fs::path file_;
    std::ifstream input_;
    Offset position_ = 0;
public:
    const Offset size;
    explicit Movie(const fs::path& file) : file_(file), input_(file, std::ios::binary), size(fs::file_size(file)) {
        if (!input_ || size > 256 * 1024 * 1024) fail("Cannot read movie or movie too large");
    }
    [[noreturn]] void fail(const char* reason) const { throw std::runtime_error(file_.string() + ": " + reason); }
    void read(Offset pos, Offset end, unsigned char* dest, std::size_t n) {
        if (pos + n > end) fail("Truncated movie record");
        if (pos != position_) input_.seekg(static_cast<std::streamoff>(pos));
        if (!input_.read(reinterpret_cast<char*>(dest), static_cast<std::streamsize>(n))) fail("Movie read failed");
        position_ = pos + n;
    }
    template<std::size_t N>
    Header<N> header(Offset pos, Offset end) {
        Header<N> h;
        read(pos, end, h.data, N);
        return h;
    }
};

constexpr unsigned max_hms_side = 1024;
struct HmsStats {
    Offset stored = 0, unpacked = 0;
    unsigned groups = 0;
};

struct HmsPixels {
    std::array<std::vector<std::uint8_t>, 3> planes;
    std::vector<std::uint8_t> previous, input, decoded;

    HmsPixels(unsigned width, unsigned height) {
        const auto size = width * height;
        planes[0].resize(size);
        planes[1].resize(size / 16);
        planes[2].resize(size / 16);
    }

    void apply(Movie& file, Offset pos, unsigned plane, unsigned width, unsigned mode,
               std::span<const std::uint8_t> mask, unsigned stored, unsigned unpacked) {
        auto& pixels = planes[plane];
        // All motion vectors in a group read from before the first write.
        if (mode == hms_motion) previous = pixels;
        decoded.resize(unpacked);
        // Hms::decodeLzssBlock 0x10001d70 passes equal sizes through.
        if (stored == unpacked) {
            file.read(pos, pos + stored, decoded.data(), stored);
        } else {
            input.resize(stored);
            file.read(pos, pos + stored, input.data(), stored);
            unpack_hms_group(input, decoded);
        }
        apply_hms_group(pixels, mode == hms_motion ? previous : pixels, width, mode, mask, decoded);
    }
};

// hmsDecod!VP_MB88_handler (0x100023a0): the packet length excludes the
// six-byte prefix. Each group has a mode, an MSB-first 8x8 block mask and
// a size pair (mbBuildBlockList 0x10002300, decodeLzssBlock 0x10001d70).
Offset hms_plane(Movie& file, Offset pos, Offset frame_end, unsigned plane, unsigned width,
                 unsigned height, bool first, HmsStats& stats, HmsPixels* pixels) {
    const unsigned blocks = width * height / 64;
    const auto packet = file.header<9>(pos, frame_end);
    const auto end = pos + 6 + packet.u32(1);
    const auto count = packet.u16(7);
    if (packet.data[0] != 0x20 || packet.data[5] != 0x10 || packet.data[6] != plane ||
        end > frame_end) file.fail("Invalid HMS plane packet");
    pos += 9;
    const auto bytes = (blocks + 7) / 8;
    std::array<unsigned char, max_hms_side * max_hms_side / 64 / 8> mask, replaced, deltas;
    std::fill_n(replaced.begin(), bytes, 0);
    if (first) std::fill_n(deltas.begin(), bytes, 0);
    for (unsigned group = 0; group < count; ++group) {
        const auto mode = file.header<1>(pos++, end).data[0];
        const auto block_bytes = hms_bytes_per_block(mode);
        if (!block_bytes || (first && mode == hms_motion)) file.fail("Unsupported HMS block mode");
        file.read(pos, end, mask.data(), bytes);
        pos += bytes;
        const auto padding = bytes * 8 - blocks;
        if (mask[bytes - 1] & ((1u << padding) - 1)) file.fail("Invalid HMS mask padding");
        unsigned selected = 0;
        for (unsigned i = 0; i < bytes; ++i) {
            if (mode != hms_delta) {
                if (mask[i] & replaced[i]) file.fail("Overlapping HMS block masks");
                replaced[i] |= mask[i];
            } else if (first) {
                // A delta may update an already-written tile in the same packet.
                deltas[i] |= mask[i];
            }
            selected += std::popcount(mask[i]);
        }
        const auto sizes = file.header<8>(pos, end);
        const auto unpacked = sizes.u32(0), stored = sizes.u32(4);
        pos += 8 + Offset(stored);
        if (!stored || stored > unpacked || unpacked != selected * block_bytes || pos > end)
            file.fail("Invalid HMS block lengths");
        if (pixels)
            pixels->apply(file, pos - stored, plane, width, mode, {mask.data(), bytes}, stored, unpacked);
        stats.stored += stored;
        stats.unpacked += unpacked;
        ++stats.groups;
    }
    if (pos != end) file.fail("Incomplete HMS plane");
    if (first) {
        unsigned covered = 0;
        for (unsigned i = 0; i < bytes; ++i)
            covered += std::popcount(static_cast<unsigned>(replaced[i] | deltas[i]));
        if (covered != blocks) file.fail("Incomplete HMS plane");
    }
    return pos;
}

struct HmsHeader {
    unsigned version, frames, width, height;
};
HmsHeader hms_header(Movie& file) {
    // Hms::init (0x10001aa0) reads 185 bytes; most unused bytes are not zero.
    const auto h = file.header<185>(0, file.size);
    const auto frames = h.u32(40), width = h.u16(52), height = h.u16(54);
    if (!h.tag(0, "HMGM") || h.u32(4) != 0x8000 || h.u32(44) != 0 || h.u32(48) != 4)
        file.fail("Unsupported HMS header");
    // The supplied three-plane movies have whole 8x8 tiles even on the
    // quarter-resolution planes. Bound the largest mask before reading it.
    if (!width || !height || width % 32 || height % 32 || width > max_hms_side || height > max_hms_side ||
        !frames || frames > 100000 || frames * 36 + 190 > file.size) file.fail("Invalid HMS dimensions or frame count");
    return {h.u32(4), frames, width, height};
}

struct HmsStream {
    Movie& file;
    HmsHeader header = hms_header(file);
    Offset pos = 185;
    unsigned index = 0;

    void rewind() {
        pos = 185;
        index = 0;
    }

    unsigned read(HmsStats& stats, HmsPixels* pixels = nullptr) {
        // decodeStream 0x100014af adds the +5 field to the millisecond clock.
        // In these files the +1 span includes the nine-byte frame header.
        const auto frame = file.header<9>(pos, file.size);
        const auto end = pos + frame.u32(1);
        const auto ms = frame.u32(5);
        if (frame.data[0] != 0x10 || end > file.size || !ms || ms > INT32_MAX) file.fail("Invalid HMS frame");
        pos += 9;
        for (unsigned plane = 0; plane < 3; ++plane) {
            const unsigned divisor = plane ? 4 : 1;
            pos = hms_plane(file, pos, end, plane, header.width / divisor, header.height / divisor,
                            !index, stats, pixels);
        }
        if (pos != end) file.fail("HMS frame span mismatch");
        if (++index == header.frames) {
            const auto stop = file.header<5>(pos, file.size);
            if (stop.data[0] != 0xff || stop.u32(1) || pos + 5 != file.size) file.fail("Invalid HMS end marker");
            rewind();
        }
        return ms;
    }
};

json hms(Movie& file) {
    HmsStream stream{file};
    const auto [version, frames, width, height] = stream.header;
    Offset duration = 0;
    std::uint32_t shortest = UINT32_MAX, longest = 0, unchanged = 0;
    HmsStats stats;
    for (unsigned i = 0; i < frames; ++i) {
        const auto before = stats.groups;
        const auto ms = stream.read(stats);
        duration += ms;
        shortest = std::min(shortest, ms);
        longest = std::max(longest, ms);
        if (before == stats.groups) ++unchanged;
    }
    return {{"format", "HMS"}, {"version_raw", version}, {"width", width}, {"height", height},
            {"frames", frames}, {"duration_ms", duration}, {"min_frame_ms", shortest}, {"max_frame_ms", longest},
            {"planes", 3}, {"unchanged_frames", unchanged}, {"block_groups", stats.groups},
            {"stored_block_bytes", stats.stored}, {"unpacked_block_bytes", stats.unpacked}};
}

struct Chunk {
    Header<8> header;
    Offset data;
    std::uint32_t size() const { return header.u32(4); }
    Offset end() const { return data + size(); }
    Offset next() const { return end() + (size() & 1); }
    Offset list(Movie& file, std::string_view name) const {
        if (!header.tag(0, "LIST") || !file.header<4>(data, end()).tag(0, name)) file.fail("Unexpected AVI list");
        return data + 4;
    }
};

Chunk chunk(Movie& file, Offset pos, Offset limit) {
    Chunk c{file.header<8>(pos, limit), pos + 8};
    if (c.next() > limit) file.fail("AVI chunk exceeds parent");
    return c;
}

struct Stream {
    Header<48> info;
    Chunk format;
    std::uint32_t scale() const { return info.u32(20); }
    std::uint32_t rate() const { return info.u32(24); }
    std::uint32_t length() const { return info.u32(32); }
};

Stream stream(Movie& file, const Chunk& list, std::string_view kind) {
    const auto h = chunk(file, list.list(file, "strl"), list.end());
    const auto fmt = chunk(file, h.next(), list.end());
    Stream s{file.header<48>(h.data, h.end()), fmt};
    if (!h.header.tag(0, "strh") || (h.size() != 56 && h.size() != 64) || !s.info.tag(0, kind) ||
        !s.rate() || !s.scale() || !s.length() || !fmt.header.tag(0, "strf") || fmt.next() != list.end())
        file.fail("Invalid AVI stream description");
    return s;
}

IntroFormat read_avi(Movie& file, json* report) {
    const auto root = file.header<12>(0, file.size);
    if (!root.tag(0, "RIFF") || root.u32(4) + Offset(8) != file.size || !root.tag(8, "AVI "))
        file.fail("Invalid AVI container");
    const auto headers = chunk(file, 12, file.size);
    const auto main = chunk(file, headers.list(file, "hdrl"), headers.end());
    const auto h = file.header<56>(main.data, main.end());
    const auto width = h.u32(32), height = h.u32(36), frames = h.u32(16), period = h.u32(0);
    if (!main.header.tag(0, "avih") || main.size() != 56 || !(h.u32(12) & 0x10) || h.u32(24) != 2 ||
        !period || !width || !height || width > INT32_MAX || height > INT32_MAX) file.fail("Invalid AVI main header");
    const auto first = chunk(file, main.next(), headers.end());
    const auto second = chunk(file, first.next(), headers.end());
    if (second.next() != headers.end()) file.fail("Unexpected AVI stream count");
    const auto video = stream(file, first, "vids");
    const auto bitmap = file.header<40>(video.format.data, video.format.end());
    if (!video.info.tag(4, "IV50") || video.length() != frames || video.info.u32(44) != 0 ||
        (1000000ULL * video.scale() + video.rate() / 2) / video.rate() != period ||
        video.format.size() != 40 || bitmap.u32(0) != 40 || bitmap.u32(4) != width || bitmap.u32(8) != height ||
        bitmap.u16(12) != 1 || bitmap.u16(14) != 24 || !bitmap.tag(16, "IV50")) file.fail("Invalid AVI video format");
    const auto audio = stream(file, second, "auds");
    const auto wave = file.header<22>(audio.format.data, audio.format.end());
    const auto channels = wave.u16(2), hz = wave.u32(4), align = wave.u16(12), samples = wave.u16(18);
    const auto coefficients = wave.u16(20);
    if (wave.u16(0) != 2 || !channels || channels > 2 || !hz || wave.u16(14) != 4 ||
        !coefficients || wave.u16(16) != 4 + 4 * coefficients || audio.format.size() != 18 + wave.u16(16) ||
        align < 7 * channels || samples != 2 + (align - 7 * channels) * 2 / channels ||
        wave.u32(8) != Offset(hz) * align / samples || audio.rate() != wave.u32(8) ||
        audio.scale() != align || audio.info.u32(44) != align) file.fail("Invalid AVI ADPCM format");

    auto media = chunk(file, headers.next(), file.size);
    if (media.header.tag(0, "JUNK")) media = chunk(file, media.next(), file.size);
    auto pos = media.list(file, "movi");
    const auto index = chunk(file, media.next(), file.size);
    if (!index.header.tag(0, "idx1") || index.size() % 16 || index.size() / 16 > 100000)
        file.fail("Invalid AVI index");
    if (index.next() != file.size) {
        const auto trailer = chunk(file, index.next(), file.size);
        trailer.list(file, "PRMI"); // Opaque metadata following the original intro's index.
        if (trailer.next() != file.size) file.fail("Unexpected data after AVI trailer");
    }
    Offset video_bytes = 0, audio_bytes = 0;
    unsigned video_chunks = 0, audio_chunks = 0;
    // idx1 offsets are relative to the movi FourCC, not to the first packet.
    // Walk both in lockstep: an index cannot point into payload or skip a chunk.
    for (auto at = index.data; at < index.end(); at += 16) {
        const auto entry = file.header<16>(at, index.end());
        const auto packet = chunk(file, pos, media.end());
        if (entry.u32(0) != packet.header.u32(0) || entry.u32(8) != pos - media.data ||
            !packet.size() || entry.u32(12) != packet.size()) file.fail("AVI index does not match media");
        if (entry.tag(0, "00dc")) {
            video_bytes += packet.size();
            ++video_chunks;
        } else if (entry.tag(0, "01wb") && packet.size() % align == 0) {
            audio_bytes += packet.size();
            ++audio_chunks;
        } else file.fail("Invalid AVI media packet");
        pos = packet.next();
    }
    if (pos != media.end() || video_chunks != frames || audio_bytes / align != audio.length())
        file.fail("AVI stream lengths disagree with media");
    if (report) *report = {{"format", "AVI"}, {"width", width}, {"height", height}, {"frames", frames},
            {"frame_us", period}, {"duration_ms", Offset(period) * frames / 1000},
            {"index_entries", index.size() / 16}, {"media_bytes", media.size() - 4},
            {"video", {{"codec", "IV50"}, {"rate", video.rate()}, {"scale", video.scale()},
                       {"bits_per_pixel", bitmap.u16(14)}, {"bytes", video_bytes}}},
            {"audio", {{"format_tag", wave.u16(0)}, {"codec", "MS ADPCM"}, {"channels", channels},
                       {"bits_per_sample", wave.u16(14)},
                       {"sample_rate_hz", hz}, {"block_bytes", align}, {"samples_per_block", samples},
                       {"blocks", audio.length()}, {"chunks", audio_chunks}, {"bytes", audio_bytes}}}};
    return {width, height, frames, period, channels, hz, Offset(samples) * audio.length()};
}
} // namespace

struct HmsMovie::Decoder {
    Movie file;
    HmsStream stream{file};
    HmsPixels pixels{stream.header.width, stream.header.height};
    explicit Decoder(const fs::path& path) : file(path) {}

    void validate_output(std::span<std::uint8_t> rgba) const {
        if (rgba.size() != stream.header.width * stream.header.height * 4)
            file.fail("Incorrect HMS output size");
    }

    void write_picture(std::span<std::uint8_t> rgba) const {
        const auto& planes = pixels.planes;
        hms_to_rgba(planes[0], planes[1], planes[2], stream.header.width, rgba);
    }
};

HmsMovie::HmsMovie(const fs::path& file) : decoder_(std::make_unique<Decoder>(file)) {}
HmsMovie::~HmsMovie() = default;
unsigned HmsMovie::width() const { return decoder_->stream.header.width; }
unsigned HmsMovie::height() const { return decoder_->stream.header.height; }
unsigned HmsMovie::frames() const { return decoder_->stream.header.frames; }

bool HmsMovie::next(std::span<std::uint8_t> rgba) {
    decoder_->validate_output(rgba);
    HmsStats stats;
    decoder_->stream.read(stats, &decoder_->pixels);
    if (!stats.groups) return false;
    decoder_->write_picture(rgba);
    return true;
}

void MenuHmsPlayback::play(bool loop, Clock::time_point now) {
    // Main_Menu 1001bcd0 changes the repeat option even on a started player.
    loop_ = loop;
    if (started_) return;
    started_ = playing_ = true;
    last_step_ = now;
}

void MenuHmsPlayback::stop() {
    // Main_Menu 1001bd10 leaves the cursor and displayed image in place.
    started_ = playing_ = false;
}

MenuHmsPlayback::Step MenuHmsPlayback::advance(Clock::time_point now, std::span<std::uint8_t> rgba) {
    if (!playing_ || now - last_step_ < interval) return Step::waiting;
    // Main_Menu 1001c080 samples the current clock before making one attempt.
    last_step_ = now;
    if (cursor_ >= frames()) {
        // HMS 100026fe checks the cursor before decoding. One-shot completion
        // clears only the decoder's playing flag, not the menu's started flag.
        if (!loop_) {
            playing_ = false;
            return Step::held;
        }
        // The menu increments the reset cursor but retains the previous image.
        cursor_ = 1;
        header_pending_ = true;
        movie_.decoder_->stream.rewind();
        return Step::held;
    }
    ++cursor_;
    if (header_pending_) {
        header_pending_ = false;
        if (cursor_ != 1) return Step::held;
        movie_.decoder_->validate_output(rgba);
        movie_.decoder_->write_picture(rgba);
        return Step::changed;
    }
    return movie_.next(rgba) ? Step::changed : Step::held;
}

IntroFormat intro_format(const fs::path& file) {
    Movie movie(file);
    const auto format = read_avi(movie, nullptr);
    if (format.width > 1920 || format.height > 1080 || format.frame_us < 10000 || format.frame_us > 1000000 ||
        format.sample_rate < 8000 || format.sample_rate > 96000 ||
        format.sample_frames > 600ULL * format.sample_rate || Offset(format.frames) * format.frame_us > 600000000)
        movie.fail("Unsupported intro dimensions, duration or rate");
    return format;
}

json inspect_movie_data(const fs::path& file) {
    const auto key = resource_key(file.filename().string());
    Movie movie(file);
    if (key.ends_with(".hms")) return hms(movie);
    if (key.ends_with(".avi")) {
        json report;
        read_avi(movie, &report);
        return report;
    }
    movie.fail("Unsupported movie type");
}
} // namespace boarder
