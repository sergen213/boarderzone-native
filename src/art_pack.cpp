#include "art_pack.hpp"
#include "art_release.hpp"
#include "installation.hpp"

#include <algorithm>
#include <archive.h>
#include <archive_entry.h>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <map>
#include <mutex>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace boarder {
namespace {
using Bytes = std::unique_ptr<unsigned char[]>;
constexpr int read_flags = O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC;
const auto disabled_filename = std::string(art_filename) + ".disabled";

struct File {
    int fd;
    explicit File(int descriptor) : fd(descriptor) {}
    File(const File&) = delete;
    File(File&& other) noexcept : fd(std::exchange(other.fd, -1)) {}
    ~File() { if (fd >= 0) close(fd); }
};

fs::path art_directory() {
    return default_installation().parent_path() / "art";
}

File open_directory() {
    return File(open(art_directory().c_str(), read_flags | O_DIRECTORY));
}

[[noreturn]] void io_error(const char* reason) {
    throw std::system_error(errno, std::generic_category(), reason);
}

bool unchanged(const struct stat& a, const struct stat& b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size &&
           a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec &&
           a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec;
}

struct stat identity(int fd) {
    struct stat info{};
    if (fd < 0 || fstat(fd, &info) || !S_ISREG(info.st_mode) ||
        info.st_size != static_cast<off_t>(art_bytes))
        throw std::runtime_error(std::string("Expected the complete art pack: ") + art_filename);
    return info;
}

// Hash the same bytes we publish or index. Only a status check can skip the read.
void verify(int fd, const struct stat& before, unsigned char* keep = nullptr, int output = -1) {
    static thread_local struct stat verified{};
    if (!keep && output < 0 && unchanged(before, verified)) return;

    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> digest(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!digest || !EVP_DigestInit_ex(digest.get(), EVP_sha256(), nullptr))
        throw std::runtime_error("Cannot initialize SHA-256");
    std::array<unsigned char, 65536> scratch;
    for (std::size_t offset = 0; offset < art_bytes;) {
        auto* destination = keep ? keep + offset : scratch.data();
        const auto count = read(fd, destination, std::min<std::size_t>(scratch.size(), art_bytes - offset));
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0 || !EVP_DigestUpdate(digest.get(), destination, count))
            throw std::runtime_error("Cannot read the complete art pack");
        if (output >= 0) {
            for (ssize_t written = 0; written < count;) {
                const auto part = write(output, destination + written, count - written);
                if (part < 0 && errno == EINTR) continue;
                if (part < 0) io_error("Cannot write the art pack");
                if (!part) throw std::runtime_error("Incomplete art pack write");
                written += part;
            }
        }
        offset += count;
    }
    struct stat after{};
    std::array<unsigned char, 32> hash;
    if (fstat(fd, &after) || !unchanged(before, after) || !EVP_DigestFinal_ex(digest.get(), hash.data(), nullptr))
        throw std::runtime_error("Cannot verify the art pack");
    constexpr char hex[] = "0123456789abcdef";
    static_assert(sizeof(art_sha256) == 2 * hash.size() + 1);
    for (std::size_t i = 0; i < hash.size(); ++i)
        if (art_sha256[2 * i] != hex[hash[i] >> 4] || art_sha256[2 * i + 1] != hex[hash[i] & 15])
            throw std::runtime_error("Art pack SHA-256 mismatch. Choose an unmodified copy of " +
                                     std::string(art_filename));
    verified = before;
}

// Keep the preference in the filename so a normal copy of a portable profile
// preserves it. Only move a verified pack, and never replace the other name.
struct InstalledFile {
    bool enabled = true;
    File file;

    explicit InstalledFile(int directory) : file(openat(directory, art_filename, read_flags)) {
        if (file.fd < 0 && errno == ENOENT) {
            enabled = false;
            file.fd = openat(directory, disabled_filename.c_str(), read_flags);
        }
    }

    const char* name() const { return enabled ? art_filename : disabled_filename.c_str(); }

    void set_enabled(int directory, bool value) const {
        if (value == enabled) return;
        const char* destination = value ? art_filename : disabled_filename.c_str();
        if (renameat2(directory, name(), directory, destination, RENAME_NOREPLACE))
            io_error("Cannot rename the art pack to save its setting");
    }
};

bool available(bool require_enabled) {
    try {
        const auto directory = open_directory();
        if (directory.fd < 0) return false;
        const InstalledFile pack(directory.fd);
        if (pack.file.fd < 0 || (require_enabled && !pack.enabled)) return false;
        verify(pack.file.fd, identity(pack.file.fd));
        return true;
    } catch (const std::runtime_error&) {
        return false;
    }
}

struct StagingFile {
    int directory;
    std::string path;
    const char* name() const { return path.c_str() + path.rfind('/') + 1; }
    ~StagingFile() { if (!path.empty()) unlinkat(directory, name(), 0); }
};
} // namespace

bool art_pack_installed() { return available(false); }
bool art_pack_enabled() { return available(true); }

void set_art_pack_enabled(bool value) {
    const auto directory = open_directory();
    if (directory.fd < 0) io_error("Cannot open the art pack directory");
    const InstalledFile pack(directory.fd);
    verify(pack.file.fd, identity(pack.file.fd));
    pack.set_enabled(directory.fd, value);
}

void install_art_pack(const fs::path& source) {
    File input(open(source.c_str(), read_flags));
    if (input.fd < 0) io_error("Cannot open the selected art pack");
    const auto source_info = identity(input.fd);

    const auto root = art_directory();
    fs::create_directories(root);
    File directory(open(root.c_str(), read_flags | O_DIRECTORY));
    if (directory.fd < 0) io_error("Cannot open the art pack directory");
    const InstalledFile existing(directory.fd);
    if (existing.file.fd >= 0 || errno != ENOENT) {
        try {
            verify(existing.file.fd, identity(existing.file.fd));
        } catch (const std::runtime_error&) {
            throw std::runtime_error("Move the existing file or link aside before installing the art pack: " +
                                     (root / existing.name()).string());
        }
        verify(input.fd, source_info);
        existing.set_enabled(directory.fd, true);
        return;
    }

    StagingFile staging{directory.fd, "/proc/self/fd/" + std::to_string(directory.fd) + "/.art-XXXXXX"};
    File output(mkostemp(staging.path.data(), O_CLOEXEC));
    if (output.fd < 0) {
        staging.path.clear();
        io_error("Cannot stage the art pack");
    }
    verify(input.fd, source_info, nullptr, output.fd);
    if (fsync(output.fd)) io_error("Cannot flush the art pack");
    if (renameat2(directory.fd, staging.name(), directory.fd, art_filename, RENAME_NOREPLACE))
        io_error("Cannot publish the art pack");
    staging.path.clear();
}

namespace {
using Digest = std::array<unsigned char, 32>;

struct Image {
    off_t offset;
    std::size_t size;
    Digest digest;
};

// The first load derives a compact index from the exact pinned archive. Later
// courses keep only images actually requested, not the whole pack in memory.
struct Index {
    struct stat file_info;
    std::map<std::string, Image, std::less<>> images;

    bool build(int fd) {
        const auto bytes = std::make_unique_for_overwrite<unsigned char[]>(art_bytes);
        verify(fd, file_info, bytes.get());
        std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
        auto* handle = reader.get();
        if (!handle || archive_read_support_format_tar(handle) != ARCHIVE_OK ||
            archive_read_open_memory(handle, bytes.get(), art_bytes) != ARCHIVE_OK) return false;
        for (;;) {
            archive_entry* entry = nullptr;
            const auto status = archive_read_next_header(handle, &entry);
            if (status == ARCHIVE_EOF) return !images.empty();
            if (status != ARCHIVE_OK || archive_format(handle) != ARCHIVE_FORMAT_TAR_USTAR ||
                archive_entry_filetype(entry) != AE_IFREG || archive_entry_hardlink(entry) ||
                !archive_entry_pathname(entry)) return false;
            std::string_view name(archive_entry_pathname(entry));
            if (!name.starts_with("data/") || !(name.ends_with(".jpg") || name.ends_with(".png"))) return false;
            name.remove_suffix(4);
            auto key = resource_key(name);
            if (key != name || !(name.ends_with(".jpg") || name.ends_with(".tga"))) return false;
            // The unfiltered USTAR reader points at the raw payload. Never
            // extract archive paths into the filesystem.
            const auto offset = archive_filter_bytes(handle, 0);
            const auto size = archive_entry_size(entry);
            if (offset < 0 || size <= 0 || static_cast<std::uint64_t>(offset) > art_bytes ||
                static_cast<std::uint64_t>(size) > art_bytes - offset) return false;
            Image image{offset, static_cast<std::size_t>(size), {}};
            if (!EVP_Digest(bytes.get() + offset, image.size, image.digest.data(), nullptr, EVP_sha256(), nullptr) ||
                !images.try_emplace(std::move(key), image).second || archive_read_data_skip(handle) != ARCHIVE_OK)
                return false;
        }
    }
};
} // namespace

struct ArtPack::Contents {
    File file;
    std::shared_ptr<const Index> index;
    mutable std::mutex mutex;
    mutable std::map<std::string_view, Bytes> loaded;

    Contents(File source, std::shared_ptr<const Index> verified)
        : file(std::move(source)), index(std::move(verified)) {}
};

ArtPack ArtPack::load() {
    ArtPack pack;
    try {
        const auto directory = open_directory();
        if (directory.fd < 0) return {};
        File file(openat(directory.fd, art_filename, read_flags));
        if (file.fd < 0) return {};
        static std::mutex mutex;
        static std::shared_ptr<const Index> index;
        static std::weak_ptr<const Contents> active;
        const std::lock_guard lock(mutex);
        const auto info = identity(file.fd);
        if (!index || !unchanged(info, index->file_info)) {
            auto next = std::make_shared<Index>();
            next->file_info = info;
            if (!next->build(file.fd)) return {};
            index = std::move(next);
            active.reset();
        }
        pack.contents_ = active.lock();
        if (!pack.contents_) {
            pack.contents_ = std::make_shared<Contents>(std::move(file), index);
            active = pack.contents_;
        }
    } catch (const std::runtime_error&) {
        return {};
    }
    return pack;
}

std::span<const unsigned char> ArtPack::find(std::string_view logical_resource) const {
    if (!contents_) return {};
    const auto& images = contents_->index->images;
    const auto entry = images.find(logical_resource);
    if (entry == images.end()) return {};
    const auto& [key, image] = *entry;
    const std::lock_guard lock(contents_->mutex);
    auto& bytes = contents_->loaded[key];
    if (!bytes) {
        // The installed file can be truncated or changed in place. Never map
        // its pages into the decoder or expose bytes we have not verified.
        auto buffer = std::make_unique_for_overwrite<unsigned char[]>(image.size);
        for (std::size_t position = 0; position < image.size;) {
            const auto count = pread(contents_->file.fd, buffer.get() + position, image.size - position,
                                     image.offset + static_cast<off_t>(position));
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) return {};
            position += count;
        }
        Digest digest;
        if (!EVP_Digest(buffer.get(), image.size, digest.data(), nullptr, EVP_sha256(), nullptr) ||
            digest != image.digest) return {};
        bytes = std::move(buffer);
    }
    return {bytes.get(), image.size};
}
} // namespace boarder
