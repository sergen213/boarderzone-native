#include "launcher_payload.hpp"

#include <array>
#include <cerrno>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/sendfile.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace boarder {
namespace {

namespace fs = std::filesystem;
constexpr auto proc_executable = "/proc/self/exe";
constexpr auto desktop_name = "io.github.sergen213.BoarderZoneNative.desktop";
constexpr auto ownership_attribute = "user.boarderzone.launcher-payload";

struct File {
    int fd;
    explicit File(int descriptor) : fd(descriptor) {}
    File(File&& other) noexcept : fd(std::exchange(other.fd, -1)) {}
    File(const File&) = delete;
    ~File() { if (fd >= 0) close(fd); }
};

struct AppImage {
    fs::path path;
    File file;
    struct stat info;
};

[[noreturn]] void io_error(const char* what, const fs::path& path) {
    const int error = errno;
    throw std::system_error(error, std::generic_category(), std::string(what) + ": " + path.string());
}

fs::path process_executable() {
    std::error_code error;
    auto path = fs::read_symlink(proc_executable, error);
    if (!path.is_absolute() || !fs::equivalent(path, proc_executable, error)) return {};
    return path;
}

fs::path packaged_directory(const fs::path& executable) {
    const auto bin = executable.parent_path();
    const auto usr = bin.parent_path();
    if (executable.filename() != "boarderzone-native" || bin.filename() != "bin" || usr.filename() != "usr")
        return {};
    const auto appdir = usr.parent_path();
    std::error_code error;
    return fs::is_regular_file(appdir / desktop_name, error) ? appdir : fs::path{};
}

bool runtime_directory_matches(const fs::path& appdir) {
    const auto* runtime_dir = std::getenv("APPDIR");
    std::error_code error;
    return runtime_dir && *runtime_dir == '/' && fs::equivalent(runtime_dir, appdir, error);
}

std::optional<AppImage> open_appimage(const fs::path& appdir) {
    std::error_code error;
    if (!fs::is_regular_file(fs::symlink_status(appdir / "AppRun", error))) return std::nullopt;
    const auto* path = std::getenv("APPIMAGE");
    if (!path || *path != '/') return std::nullopt;

    File file(open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC));
    struct stat info{};
    if (file.fd < 0 || fstat(file.fd, &info) || !S_ISREG(info.st_mode)) return std::nullopt;
    char header[11];
    ssize_t count;
    do { count = pread(file.fd, header, sizeof(header), 0); } while (count < 0 && errno == EINTR);
    if (count != static_cast<ssize_t>(sizeof(header))) return std::nullopt;
    const std::string_view signature(header, sizeof(header));
    if (!signature.starts_with("\x7f" "ELF") || signature.substr(8) != "AI\x02") return std::nullopt;
    return AppImage{path, std::move(file), info};
}

bool same_file(const struct stat& a, const struct stat& b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

bool same_contents(const struct stat& a, const struct stat& b) {
    return same_file(a, b) && a.st_size == b.st_size && a.st_mtim.tv_sec == b.st_mtim.tv_sec &&
           a.st_mtim.tv_nsec == b.st_mtim.tv_nsec;
}

std::string stamp(const struct stat& info) {
    return std::to_string(info.st_dev) + ":" + std::to_string(info.st_ino) + ":" +
        std::to_string(info.st_size) + ":" + std::to_string(info.st_mtim.tv_sec) + ":" +
        std::to_string(info.st_mtim.tv_nsec) + "\n";
}

std::string source_stamp(const struct stat& info) {
    return stamp(info) + std::to_string(info.st_ctim.tv_sec) + ":" + std::to_string(info.st_ctim.tv_nsec);
}

struct StagingFile {
    int directory;
    std::string path;
    const char* name() const { return path.c_str() + path.rfind('/') + 1; }
    ~StagingFile() { if (!path.empty()) unlinkat(directory, name(), 0); }
};

[[noreturn]] void occupied(const fs::path& target) {
    throw std::runtime_error("Move the existing file or link aside before installing the launcher: " + target.string());
}

fs::path install_copy(const fs::path& launcher_directory, const char* name,
                      int source, const struct stat& source_info) {
    const auto target = launcher_directory / name;
    File directory(open(launcher_directory.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (directory.fd < 0) io_error("Cannot open launcher directory", launcher_directory);
    // Two imports can finish at once; serialize updates without a separate lock file.
    int locked;
    do { locked = flock(directory.fd, LOCK_EX); } while (locked < 0 && errno == EINTR);
    if (locked < 0) io_error("Cannot lock launcher directory", launcher_directory);

    const auto source_version = source_stamp(source_info);
    struct stat existing{};
    const bool replace = !fstatat(directory.fd, name, &existing, AT_SYMLINK_NOFOLLOW);
    if (!replace && errno != ENOENT) io_error("Cannot inspect installed launcher payload", target);
    if (replace) {
        if (!S_ISREG(existing.st_mode)) occupied(target);
        if (same_file(existing, source_info) && (existing.st_mode & S_IXUSR)) return target;
        if (existing.st_nlink != 1 || existing.st_uid != geteuid()) occupied(target);
        File current(openat(directory.fd, name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC));
        struct stat opened{};
        if (current.fd < 0 || fstat(current.fd, &opened) || !same_contents(existing, opened)) occupied(target);
        // The stamp is attached to our inode, not a separately replaceable marker file.
        std::array<char, 512> marker;
        const auto size = fgetxattr(current.fd, ownership_attribute, marker.data(), marker.size());
        const auto prefix = stamp(existing);
        if (size < 0 || !std::string_view(marker.data(), size).starts_with(prefix)) occupied(target);
        if ((existing.st_mode & S_IXUSR) && std::string_view(marker.data(), size).substr(prefix.size()) == source_version)
            return target;
    }

    StagingFile staging{directory.fd, "/proc/self/fd/" + std::to_string(directory.fd) + "/.payload-XXXXXX"};
    File temporary(mkostemp(staging.path.data(), O_CLOEXEC));
    if (temporary.fd < 0) {
        staging.path.clear();
        io_error("Cannot create launcher payload", target);
    }
    off_t offset = 0;
    while (offset < source_info.st_size) {
        const auto remaining = source_info.st_size - offset;
        const auto count = sendfile(temporary.fd, source, &offset, remaining > (1 << 30) ? (1 << 30) : remaining);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) io_error("Cannot copy launcher payload", target);
        if (!count) throw std::runtime_error("Launcher payload source was truncated during installation");
    }
    struct stat written{}, after{};
    if (fstat(source, &after)) io_error("Cannot recheck launcher payload source", target);
    if (!same_contents(source_info, after) || source_info.st_ctim.tv_sec != after.st_ctim.tv_sec ||
        source_info.st_ctim.tv_nsec != after.st_ctim.tv_nsec)
        throw std::runtime_error("Launcher payload source changed during installation");
    if (fchmod(temporary.fd, 0700) || fstat(temporary.fd, &written))
        io_error("Cannot make launcher payload executable", target);
    const auto marker = stamp(written) + source_version;
    if (fsetxattr(temporary.fd, ownership_attribute, marker.data(), marker.size(), 0))
        io_error("Cannot record launcher payload ownership", target);
    if (fsync(temporary.fd)) io_error("Cannot flush launcher payload", target);

    if (renameat2(directory.fd, staging.name(), directory.fd, name, replace ? RENAME_EXCHANGE : RENAME_NOREPLACE))
        io_error("Cannot publish launcher payload", target);
    if (replace) {
        // Exchange avoids silently destroying a file created by a concurrent non-installer.
        struct stat displaced{};
        if (fstatat(directory.fd, staging.name(), &displaced, AT_SYMLINK_NOFOLLOW) || !same_contents(existing, displaced)) {
            if (renameat2(directory.fd, staging.name(), directory.fd, name, RENAME_EXCHANGE)) {
                staging.path.clear();
                io_error("Cannot restore previous launcher payload", target);
            }
            occupied(target);
        }
    } else {
        staging.path.clear();
    }
    return target;
}

} // namespace

std::optional<fs::path> running_appimage() {
    const auto appdir = packaged_directory(process_executable());
    if (!appdir.empty() && runtime_directory_matches(appdir)) {
        if (auto image = open_appimage(appdir)) return std::move(image->path);
    }
    return std::nullopt;
}

std::optional<fs::path> adjacent_launcher_file(const fs::path& name) {
    const auto executable = process_executable();
    if (executable.empty()) return std::nullopt;
    std::error_code error;
    if (const auto appdir = packaged_directory(executable); !appdir.empty()) {
        // Prefer the file beside the AppImage or the extracted package's AppRun.
        const auto image = running_appimage();
        auto candidate = (image ? image->parent_path() : appdir) / name;
        if (fs::is_regular_file(candidate, error)) return candidate;
    }
    auto candidate = executable.parent_path() / name;
    if (fs::is_regular_file(candidate, error)) return candidate;
    return std::nullopt;
}
LauncherPayload install_launcher_payload(const fs::path& launcher_directory) {
    const auto executable = process_executable();
    if (executable.empty()) throw std::runtime_error("Cannot locate the running launcher executable");
    if (const auto appdir = packaged_directory(executable); !appdir.empty()) {
        const auto missing_image = [] {
            return std::runtime_error(
                "Cannot locate the running AppImage; reopen the original AppImage to install the launcher");
        };
        if (runtime_directory_matches(appdir)) {
            if (auto image = open_appimage(appdir)) {
                return {install_copy(fs::absolute(launcher_directory), "BoarderZoneNative.AppImage",
                                     image->file.fd, image->info), true};
            }
            throw missing_image();
        }
        const auto name = appdir.filename().native();
        if (name.starts_with(".mount_") || name.starts_with("appimage_extracted_")) throw missing_image();
        const auto app_run = appdir / "AppRun";
        std::error_code error;
        if (!fs::is_regular_file(fs::symlink_status(app_run, error)) || access(app_run.c_str(), X_OK))
            throw std::runtime_error("Cannot run the extracted package launcher: " + app_run.string());
        return {app_run, false};
    }

    File file(open(proc_executable, O_RDONLY | O_CLOEXEC));
    struct stat info{};
    if (file.fd < 0 || fstat(file.fd, &info)) io_error("Cannot open the running launcher executable", executable);
    return {install_copy(fs::absolute(launcher_directory), "boarderzone-native", file.fd, info), false};
}

} // namespace boarder
