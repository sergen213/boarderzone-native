#include "cue_sheet.hpp"

#include <array>
#include <stdexcept>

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
} // namespace

CueTrack parse_cue_sheet(std::string_view text) {
    if (text.size() > cue_sheet_limit) throw std::runtime_error("CUE sheet exceeds size limit");
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    for (unsigned char c : text)
        if ((c < 32 && c != '\t' && c != '\n' && c != '\r') || c == 127)
            throw std::runtime_error("Invalid control character in CUE sheet");

    CueTrack data;
    std::array<std::string_view, 99> files;
    std::size_t file_count = 0, data_file = 0, file_frame_size = 0;
    std::optional<unsigned> previous_frame;
    enum class Track { none, audio, data } track = Track::none;
    enum class Gap { none, pre, post } gap = Gap::none;
    int track_number = 0, index = -1;
    while (!text.empty()) {
        auto line = text.substr(0, text.find_first_of("\r\n"));
        text.remove_prefix(line.size());
        if (!text.empty()) text.remove_prefix(1);
        skip_space(line);
        auto command = word(line);
        if (command.empty() || same(command, "REM") || same(command, "TITLE") ||
            same(command, "PERFORMER") || same(command, "SONGWRITER") || same(command, "CATALOG") ||
            same(command, "ISRC") || same(command, "FLAGS")) continue;

        if (same(command, "FILE")) {
            if (file_count && index < 1) throw std::runtime_error("Incomplete CUE file or track");
            auto name = binary_name(line);
            if (file_count == files.size()) throw std::runtime_error("Too many CUE files");
            for (std::size_t i = 0; i < file_count; ++i)
                if (same(files[i], name)) throw std::runtime_error("Repeated CUE filename");
            files[file_count++] = name;
            file_frame_size = 0;
            previous_frame.reset();
            track = Track::none;
            index = -1;
        } else if (same(command, "TRACK")) {
            if (!file_count || (track != Track::none && index < 1) ||
                two_digits(word(line)) != track_number + 1)
                throw std::runtime_error("Missing or out-of-order CUE track");
            ++track_number;
            auto mode = word(line);
            track = same(mode, "AUDIO") ? Track::audio : Track::data;
            auto width = same(mode, "MODE1/2048") ? payload_size : raw_size;
            if (file_frame_size && file_frame_size != width)
                throw std::runtime_error("Mixed frame sizes in one CUE file");
            file_frame_size = width;
            if (track == Track::data) {
                if (!same(mode, "MODE1/2048") && !same(mode, "MODE1/2352") && !same(mode, "MODE2/2352"))
                    throw std::runtime_error("Unsupported CUE data track mode");
                if (data_file) throw std::runtime_error("Multiple CUE data tracks");
                data_file = file_count;
                data.filename = files[file_count - 1];
                data.frame_size = width;
                data.mode_ = same(mode, "MODE2/2352") ? std::byte{2} : std::byte{1};
            }
            index = -1;
            gap = Gap::none;
        } else if (same(command, "PREGAP")) {
            // Explicit gaps are synthetic and don't change stored frame offsets.
            if (track == Track::none || gap != Gap::none || index >= 0)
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
            if (track == Track::none || gap == Gap::post || (index < 0 ? next > 1 : next != index + 1) ||
                (gap == Gap::pre && next == 0) || (previous_frame && frame <= *previous_frame))
                throw std::runtime_error("Invalid or out-of-order CUE index");
            index = next;
            previous_frame = frame;
            if (file_count == data_file) {
                data.last_index_ = frame;
                if (track == Track::data && index == 1) data.first_frame_ = frame;
                if (track == Track::audio && !data.end_frame_) data.end_frame_ = frame;
            }
        } else {
            throw std::runtime_error("Unsupported CUE directive");
        }
        if (!line.empty()) throw std::runtime_error("Unexpected trailing CUE fields");
    }
    if (index < 1 || !data_file) throw std::runtime_error("Incomplete CUE sheet or missing data track");
    return data;
}

CueRange CueTrack::range(std::uint64_t file_size) const {
    const auto count = file_size / frame_size;
    if (file_size % frame_size || count <= last_index_)
        throw std::runtime_error("Partial BIN frame or CUE index outside the file");
    const auto frames = end_frame_.value_or(count) - first_frame_;
    return {first_frame_ * frame_size, frames * frame_size, frames * payload_size};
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
