#include "cd_track.hpp"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <stdexcept>
#include <utility>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace boarder::detail {
namespace {
struct Descriptor {
    int fd;
    ~Descriptor() { if (fd >= 0) close(fd); }
};
} // namespace

int CdTrack::open_image(const std::filesystem::path& file, CueRange range) {
    if (!range.size || range.offset % sector_bytes || range.size % sector_bytes || range.logical_size != range.size)
        throw std::runtime_error("Invalid CD audio sector range");

    auto invalid_image = [&] { return std::runtime_error("Cannot open regular CD audio image: " + file.string()); };
    if (!file.has_filename() || file.native().find('\0') != std::filesystem::path::string_type::npos)
        throw invalid_image();

    // Recheck the path at playback, without following a directory or file link.
    Descriptor parent{AT_FDCWD};
    for (const auto& part : file.parent_path()) {
        const int next = openat(parent.fd, part.c_str(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (next < 0) throw invalid_image();
        if (parent.fd >= 0) close(parent.fd);
        parent.fd = next;
    }
    Descriptor image{openat(parent.fd, file.filename().c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
    struct stat info{};
    if (image.fd < 0 || fstat(image.fd, &info) || !S_ISREG(info.st_mode) || info.st_size < 0)
        throw invalid_image();
    const auto size = static_cast<std::uint64_t>(info.st_size);
    if (range.offset > size || range.size > size - range.offset)
        throw std::runtime_error("CD audio sector range exceeds image: " + file.string());
    return std::exchange(image.fd, -1);
}

CdTrack::CdTrack(const std::filesystem::path& file, CueRange range)
    : descriptor_(open_image(file, range)), range_(range) {}

CdTrack::~CdTrack() { close(descriptor_); }

void CdTrack::rewind() { position_ = 0; }

std::span<const std::int16_t> CdTrack::next() {
    constexpr auto block_bytes = block_sectors * sector_bytes;
    const auto bytes = std::min<std::uint64_t>(range_.size - position_, block_bytes);
    if (!bytes) return {};

    auto samples = std::span(pcm_).first(bytes / sizeof(std::int16_t));
    auto encoded = std::as_writable_bytes(samples);
    for (std::size_t done = 0; done < encoded.size();) {
        const auto offset = static_cast<off_t>(range_.offset + position_ + done);
        const auto count = pread(descriptor_, encoded.data() + done, encoded.size() - done, offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) throw std::runtime_error("Cannot read complete CD audio block");
        done += static_cast<std::size_t>(count);
    }
    position_ += bytes;
    if constexpr (std::endian::native == std::endian::big)
        for (auto& sample : samples) sample = std::byteswap(sample);
    return samples;
}
} // namespace boarder::detail
