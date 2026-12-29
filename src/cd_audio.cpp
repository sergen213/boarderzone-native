#include "cd_audio.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <span>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
namespace fs = std::filesystem;

// Audio-bearing BINs store raw sectors at 75 frames per second.
constexpr std::uint64_t disc_byte_limit = 100ULL * 60 * 75 * 2352;

bool same_name(std::string_view a, std::string_view b) {
    auto lower = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; };
    return std::ranges::equal(a, b, {}, lower, lower);
}

bool bin_name(std::string_view name) {
    constexpr std::string_view suffix = ".bin";
    return name.size() > suffix.size() && same_name(name.substr(name.size() - suffix.size()), suffix);
}

fs::path checked_sheet(const fs::path& sheet) {
    if (!sheet.is_absolute() || sheet.native().contains('\0') ||
        !same_name(sheet.extension().native(), ".cue"))
        throw std::runtime_error("Choose an absolute CUE sheet path");

    auto current = sheet.root_path();
    for (auto part = std::next(sheet.begin()); part != sheet.end(); ++part) {
        if (part->native() == "." || part->native() == "..")
            throw std::runtime_error("Choose a CUE sheet path without traversal components");
        current /= *part;
        const auto status = fs::symlink_status(current);
        if (std::next(part) == sheet.end() ? !fs::is_regular_file(status) : !fs::is_directory(status))
            throw std::runtime_error("CUE sheet must be a regular file reached without links: " + current.string());
    }
    return fs::canonical(current);
}

struct Bin {
    std::span<const CueAudioTrack> tracks;
    fs::path file;

    std::string_view name() const { return tracks.front().filename; }
};
} // namespace

std::vector<CdSong> read_cd_audio(const std::filesystem::path& sheet) {
    const auto path = checked_sheet(sheet);
    const auto length = fs::file_size(path);
    if (length > cue_sheet_limit) throw std::runtime_error("CUE sheet exceeds size limit");
    const auto tracks = [&] {
        std::string text(static_cast<std::size_t>(length), '\0');
        std::ifstream input(path, std::ios::binary);
        if (!input.read(text.data(), static_cast<std::streamsize>(text.size())) ||
            input.peek() != std::char_traits<char>::eof() || input.bad())
            throw std::runtime_error("Cannot read CUE sheet: " + path.string());
        return parse_audio_cue_sheet(text);
    }();

    // Index only files referenced by audio tracks, never the entire directory.
    std::vector<Bin> bins;
    bins.reserve(tracks.size());
    for (std::span<const CueAudioTrack> remaining = tracks; !remaining.empty();) {
        const std::string_view name = remaining.front().filename;
        if (!bin_name(name)) throw std::runtime_error("CUE audio must use sibling BIN files: " + std::string(name));
        const auto next = std::ranges::find_if(remaining, [&](const auto& track) { return track.filename != name; });
        const auto count = static_cast<std::size_t>(next - remaining.begin());
        bins.push_back({remaining.first(count), {}});
        remaining = remaining.subspan(count);
    }
    for (const auto& entry : fs::directory_iterator(path.parent_path())) {
        const auto filename = std::prev(entry.path().end());
        const auto& leaf = filename->native();
        if (!bin_name(leaf)) continue;
        auto bin = std::ranges::find_if(bins, [&](const auto& candidate) { return same_name(candidate.name(), leaf); });
        if (bin == bins.end()) continue;
        if (!bin->file.empty()) throw std::runtime_error("Ambiguous CUE audio BIN: " + std::string(bin->name()));
        if (!fs::is_regular_file(entry.symlink_status()))
            throw std::runtime_error("CUE audio BIN must be a regular file, not a link: " + entry.path().string());
        // The directory was canonicalized and the leaf is not a link.
        bin->file = entry.path();
    }

    std::vector<CdSong> songs;
    songs.reserve(tracks.size());
    auto bytes_left = disc_byte_limit;
    for (auto& bin : bins) {
        if (bin.file.empty())
            throw std::runtime_error("Missing CUE audio BIN; keep it beside the sheet: " + std::string(bin.name()));
        const auto size = fs::file_size(bin.file);
        if (size > bytes_left) throw std::runtime_error("CUE audio BINs exceed 100 minutes of CD frames");
        bytes_left -= size;
        for (const auto& track : bin.tracks) {
            const auto range = track.range(size);
            songs.push_back({track.number, &track == &bin.tracks.back() ? std::move(bin.file) : bin.file, range});
        }
    }
    return songs;
}
} // namespace boarder
