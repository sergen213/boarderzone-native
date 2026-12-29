#include "cue_sheet.hpp"

#include <array>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
constexpr std::size_t payload_size = 2048;
constexpr std::size_t raw_size = 2352;

bool same(std::string_view a, std::string_view b) {
    auto upper = [](char c) { return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c; };
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (upper(a[i]) != upper(b[i])) return false;
    return true;
}

void skip_space(std::string_view& line) {
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
}

std::string_view word(std::string_view& line) {
    auto token = line.substr(0, line.find_first_of(" \t"));
    line.remove_prefix(token.size());
    skip_space(line);
    return token;
}

std::string_view binary_name(std::string_view& line) {
    std::string_view name;
    if (line.starts_with('"')) {
        line.remove_prefix(1);
        auto close = line.find('"');
        if (close == line.npos || close + 1 == line.size() ||
            (line[close + 1] != ' ' && line[close + 1] != '\t'))
            throw std::runtime_error("Malformed quoted CUE filename");
        name = line.substr(0, close);
        line.remove_prefix(close + 1);
        skip_space(line);
    } else {
        name = word(line);
    }
    if (name.empty() || name.size() > 255 || name.front() == ' ' || name.back() == ' ' ||
        name.back() == '.' || name.find_first_of("/\\:\"<>|?*\t") != name.npos)
        throw std::runtime_error("Unsafe CUE filename: select a sheet with sibling BIN files");
    if (!same(word(line), "BINARY")) throw std::runtime_error("Expected BINARY file in CUE sheet");
    return name;
}

int two_digits(std::string_view token) {
    if (token.size() != 2 || token[0] < '0' || token[0] > '9' || token[1] < '0' || token[1] > '9')
        throw std::runtime_error("Expected a two-digit CUE number");
    return 10 * (token[0] - '0') + (token[1] - '0');
}

unsigned frame_number(std::string_view time) {
    if (time.size() != 8 || time[2] != ':' || time[5] != ':')
        throw std::runtime_error("Expected a CUE time in mm:ss:ff format");
    int minutes = two_digits(time.substr(0, 2));
    int seconds = two_digits(time.substr(3, 2));
    int frames = two_digits(time.substr(6, 2));
    if (seconds >= 60 || frames >= 75) throw std::runtime_error("Invalid CUE time");
    return (minutes * 60 + seconds) * 75 + frames;
}

enum class CueUse { import, playback };
enum class TrackMode { audio, mode1_cooked, mode1_raw, mode2_raw };

TrackMode track_mode(std::string_view mode) {
    if (same(mode, "AUDIO")) return TrackMode::audio;
    if (same(mode, "MODE1/2048")) return TrackMode::mode1_cooked;
    if (same(mode, "MODE1/2352")) return TrackMode::mode1_raw;
    if (same(mode, "MODE2/2352")) return TrackMode::mode2_raw;
    throw std::runtime_error("Unsupported CUE data track mode");
}

std::size_t frame_width(TrackMode mode) {
    return mode == TrackMode::mode1_cooked ? payload_size : raw_size;
}

struct FileLayout {
    std::string_view name;
    std::optional<unsigned> last_index;
};

struct TrackLayout {
    std::size_t file;
    TrackMode mode;
    unsigned first_frame;
    std::optional<unsigned> end_frame;
};

struct CueLayout {
    std::array<FileLayout, 99> files{};
    std::array<TrackLayout, 99> tracks{};
    std::size_t track_count = 0;
    std::optional<std::size_t> data_track;
};

CueLayout parse_layout(std::string_view text, CueUse use) {
    if (text.size() > cue_sheet_limit) throw std::runtime_error("CUE sheet exceeds size limit");
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    for (unsigned char c : text)
        if ((c < 32 && c != '\t' && c != '\n' && c != '\r') || c == 127)
            throw std::runtime_error("Invalid control character in CUE sheet");

    CueLayout layout;
    std::size_t file_count = 0, file_frame_size = 0;
    TrackLayout* track = nullptr;
    enum class Gap { none, pre, post } gap = Gap::none;
    int index = -1;
    while (!text.empty()) {
        auto line = text.substr(0, text.find_first_of("\r\n"));
        text.remove_prefix(line.size());
        if (!text.empty()) text.remove_prefix(1);
        skip_space(line);
        auto command = word(line);
        if (command.empty() || same(command, "REM") || same(command, "TITLE") ||
            same(command, "PERFORMER") || same(command, "SONGWRITER") || same(command, "CATALOG") ||
            same(command, "ISRC")) continue;

        if (same(command, "FLAGS")) {
            if (use == CueUse::import) continue;
            if (!track || line.empty()) throw std::runtime_error("Misplaced or empty CUE flags");
            if (track->mode != TrackMode::audio) continue;
            while (!line.empty()) {
                auto flag = word(line);
                if (!same(flag, "DCP") && !same(flag, "SCMS") && !same(flag, "2CH"))
                    throw std::runtime_error("Unsupported CUE audio flag: " + std::string(flag));
            }
        } else if (same(command, "FILE")) {
            if (file_count && index < 1) throw std::runtime_error("Incomplete CUE file or track");
            auto name = binary_name(line);
            if (file_count == layout.files.size()) throw std::runtime_error("Too many CUE files");
            for (std::size_t i = 0; i < file_count; ++i)
                if (same(layout.files[i].name, name)) throw std::runtime_error("Repeated CUE filename");
            layout.files[file_count++].name = name;
            file_frame_size = 0;
            track = nullptr;
            index = -1;
        } else if (same(command, "TRACK")) {
            if (!file_count || (track && index < 1) ||
                two_digits(word(line)) != static_cast<int>(layout.track_count + 1))
                throw std::runtime_error("Missing or out-of-order CUE track");
            const auto mode = track_mode(word(line));
            const auto width = frame_width(mode);
            if (file_frame_size && file_frame_size != width)
                throw std::runtime_error("Mixed frame sizes in one CUE file");
            file_frame_size = width;
            if (mode != TrackMode::audio) {
                if (layout.data_track) throw std::runtime_error("Multiple CUE data tracks");
                layout.data_track = layout.track_count;
            }
            track = &layout.tracks[layout.track_count++];
            track->file = file_count - 1;
            track->mode = mode;
            index = -1;
            gap = Gap::none;
        } else if (same(command, "PREGAP")) {
            // Explicit gaps are synthetic and don't change stored frame offsets.
            if (!track || gap != Gap::none || index >= 0)
                throw std::runtime_error("Misplaced CUE pregap");
            frame_number(word(line));
            gap = Gap::pre;
        } else if (same(command, "POSTGAP")) {
            if (index < 1 || gap == Gap::post)
                throw std::runtime_error("Misplaced CUE postgap");
            frame_number(word(line));
            gap = Gap::post;
        } else if (same(command, "INDEX")) {
            int next = two_digits(word(line));
            auto frame = frame_number(word(line));
            if (!track || gap == Gap::post || (index < 0 ? next > 1 : next != index + 1) ||
                (gap == Gap::pre && next == 0))
                throw std::runtime_error("Invalid or out-of-order CUE index");
            auto& last_index = layout.files[track->file].last_index;
            if (last_index && frame <= *last_index)
                throw std::runtime_error("Invalid or out-of-order CUE index");
            if (index < 0 && last_index) {
                // A new track ends the preceding track at its first stored index (00 or 01).
                layout.tracks[layout.track_count - 2].end_frame = frame;
            }
            index = next;
            last_index = frame;
            if (index == 1) track->first_frame = frame;
        } else {
            throw std::runtime_error("Unsupported CUE directive");
        }
        if (!line.empty()) throw std::runtime_error("Unexpected trailing CUE fields");
    }
    if (index < 1) throw std::runtime_error("Incomplete CUE sheet");
    return layout;
}

CueRange frame_range(std::uint64_t file_size, std::size_t frame_size, std::size_t logical_frame_size,
                     std::uint64_t first_frame, std::optional<std::uint64_t> end_frame, std::uint64_t last_index) {
    const auto count = file_size / frame_size;
    if (file_size % frame_size || count <= last_index)
        throw std::runtime_error("Partial BIN frame or CUE index outside the file");
    const auto frames = end_frame.value_or(count) - first_frame;
    return {first_frame * frame_size, frames * frame_size, frames * logical_frame_size};
}
} // namespace

CueTrack parse_cue_sheet(std::string_view text) {
    const auto layout = parse_layout(text, CueUse::import);
    if (!layout.data_track)
        throw std::runtime_error("CUE sheet: missing data track. To play its audio, use Tools > Sound and music > Choose CUE.");
    const auto& track = layout.tracks[*layout.data_track];
    const auto& file = layout.files[track.file];
    CueTrack data;
    data.filename = file.name;
    data.frame_size = frame_width(track.mode);
    data.mode_ = track.mode == TrackMode::mode2_raw ? std::byte{2} : std::byte{1};
    data.first_frame_ = track.first_frame;
    data.end_frame_ = track.end_frame;
    data.last_index_ = *file.last_index;
    return data;
}

std::vector<CueAudioTrack> parse_audio_cue_sheet(std::string_view text) {
    const auto layout = parse_layout(text, CueUse::playback);
    const auto audio_count = layout.track_count - (layout.data_track ? 1 : 0);
    if (!audio_count) throw std::runtime_error("No audio tracks in CUE sheet");
    std::vector<CueAudioTrack> tracks;
    tracks.reserve(audio_count);
    for (std::size_t i = 0; i < layout.track_count; ++i) {
        const auto& track = layout.tracks[i];
        if (track.mode != TrackMode::audio) continue;
        const auto& file = layout.files[track.file];
        CueAudioTrack audio;
        audio.number = static_cast<unsigned>(i + 1);
        audio.filename = file.name;
        audio.first_frame_ = track.first_frame;
        audio.end_frame_ = track.end_frame;
        audio.last_index_ = *file.last_index;
        tracks.push_back(std::move(audio));
    }
    return tracks;
}

CueRange CueTrack::range(std::uint64_t file_size) const {
    return frame_range(file_size, frame_size, payload_size, first_frame_, end_frame_, last_index_);
}

CueRange CueAudioTrack::range(std::uint64_t file_size) const {
    return frame_range(file_size, raw_size, raw_size, first_frame_, end_frame_, last_index_);
}

std::size_t CueTrack::payload_offset(std::span<const std::byte> frame) const {
    if (frame.size() != frame_size) throw std::runtime_error("Wrong BIN frame size");
    if (frame_size == payload_size) return 0;
    if (frame[0] != std::byte{} || frame[11] != std::byte{} || frame[15] != mode_)
        throw std::runtime_error("Invalid BIN sector header or mode");
    for (int i = 1; i <= 10; ++i)
        if (frame[i] != std::byte{0xff}) throw std::runtime_error("Invalid BIN sector sync");
    if (mode_ == std::byte{1}) return 16;
    for (int i = 16; i < 20; ++i)
        if (frame[i] != frame[i + 4]) throw std::runtime_error("Invalid Mode 2 XA subheader");
    if ((frame[18] & std::byte{0x20}) != std::byte{})
        throw std::runtime_error("Mode 2 Form 2 sectors are not supported");
    return 24;
}
} // namespace boarder
