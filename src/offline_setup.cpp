#include "offline_setup.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <stdexcept>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

namespace boarder {
namespace {
using Size = std::uintmax_t;
constexpr unsigned entry_limit = 300000;
constexpr auto sandbox = "/usr/bin/bwrap";
constexpr auto extractor = "/usr/bin/innoextract";
constexpr auto sandbox_error = "Offline installer extraction requires innoextract and bubblewrap with "
    "file descriptor mounts and working user namespaces; install or enable them, or select an installed game";
constexpr auto invalid_setup = "Cannot unpack offline installer: select a supported, unencrypted Inno Setup "
    "installer with all its numbered .bin files, or select an installed game. Check free space. "
    "Corrupt files and extra archives requiring external tools are not supported.";

void report(const Progress& progress, std::string_view phase, Size bytes = 0) {
    if (progress && !progress(phase, bytes)) throw std::runtime_error("Import cancelled");
}

struct Descriptor {
    int fd;
    explicit Descriptor(int value) : fd(value) {}
    Descriptor(Descriptor&& other) noexcept : fd(std::exchange(other.fd, -1)) {}
    ~Descriptor() { if (fd >= 0) close(fd); }
};

std::string folded(std::string name) {
    for (char& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return name;
}

// Pin regular files, not their parent directory. Use fixed names inside the
// sandbox so that no original path is interpreted as an option or a variable.
struct Package {
    std::vector<Descriptor> files;
    std::vector<std::string> args = {
        sandbox, "--unshare-all", "--die-with-parent", "--clearenv", "--setenv", "LC_ALL", "C.UTF-8",
        "--setenv", "PATH", "/nonexistent", "--ro-bind", extractor, extractor,
        "--ro-bind", "/usr/lib", "/usr/lib", "--ro-bind-try", "/usr/lib64", "/usr/lib64",
        "--ro-bind", "/lib", "/lib", "--ro-bind-try", "/lib64", "/lib64"
    };

    void add(const fs::path& path, const std::string& name) {
        Descriptor file(open(path.c_str(), O_PATH | O_CLOEXEC | O_NOFOLLOW));
        struct stat st{};
        if (file.fd < 0 || fstat(file.fd, &st) || !S_ISREG(st.st_mode))
            throw std::runtime_error("Expected a regular file for offline installer part: " + path.string());
        if (file.fd <= STDERR_FILENO) {
            int copy = fcntl(file.fd, F_DUPFD_CLOEXEC, 3);
            if (copy < 0) throw std::runtime_error(sandbox_error);
            close(file.fd);
            file.fd = copy;
        }
        args.insert(args.end(), {"--ro-bind-fd", std::to_string(file.fd), "/in/" + name});
        files.push_back(std::move(file));
    }

    Package(const fs::path& source, const Progress& progress) {
        if (source.native().contains('\0') || folded(source.extension().string()) != ".exe")
            throw std::runtime_error("Choose the offline installer .exe, not a data slice");
        add(source, "setup.exe");
        const auto prefix = folded(source.stem().string()) + '-';
        std::array<bool, 512> parts{};
        unsigned scanned = 0;
        for (const auto& entry : fs::directory_iterator(fs::absolute(source).parent_path())) {
            if (++scanned > entry_limit) throw std::runtime_error("Too many files in offline installer folder");
            if (scanned % 512 == 0) report(progress, "Looking for offline installer parts");
            auto name = folded(entry.path().filename().string());
            if (!name.starts_with(prefix) || !name.ends_with(".bin") || name.size() <= prefix.size() + 4) continue;
            auto number = std::string_view(name).substr(prefix.size(), name.size() - prefix.size() - 4);
            if (number.front() == '0' || number.find_first_not_of("0123456789") != number.npos) continue;
            unsigned part = 0;
            if (std::from_chars(number.data(), number.data() + number.size(), part).ec != std::errc{} ||
                part > parts.size())
                throw std::runtime_error("Too many offline installer parts");
            if (parts[part - 1]) throw std::runtime_error("Duplicate offline installer part: " + name);
            parts[part - 1] = true;
            add(entry.path(), "setup-" + std::to_string(part) + ".bin");
        }
        if (!std::all_of(parts.begin(), parts.begin() + (files.size() - 1), [](bool found) { return found; }))
            throw std::runtime_error("Missing numbered offline installer .bin part");
    }
};

struct Inventory {
    Size bytes = 0;
    unsigned entries = 0, files = 0;

    void add(bool directory, Size size, Size limit) {
        if (++entries > entry_limit || size > limit - bytes)
            throw std::runtime_error("Offline installer exceeds the extraction limit");
        if (!directory) ++files;
        bytes += size;
    }
};

// --silent --list-sizes uses "bytes path" for files and "path/" for
// explicitly created directories. Reject any warning, including unused GOG
// archives or skipped encrypted files, instead of importing a partial tree.
void listed_entry(std::string_view line, Inventory& inventory, Size limit) {
    if (line.starts_with("bwrap:")) throw std::runtime_error(sandbox_error);
    bool directory = line.ends_with('/');
    Size size = 0;
    if (directory) line.remove_suffix(1);
    else {
        const auto last = line.data() + line.size();
        auto [end, error] = std::from_chars(line.data(), last, size);
        if (error != std::errc{} || end == last || *end != ' ') throw std::runtime_error(invalid_setup);
        line.remove_prefix(end - line.data() + 1);
    }
    if (line.empty() || line.size() > 2048 || line.front() == '/' || line.find_first_of(":\\\r") != line.npos ||
        line.contains('\0')) throw std::runtime_error("Unsafe offline installer path");
    unsigned depth = 0;
    for (const auto& part : fs::path(line)) {
        if (part.empty() || part == "." || part == ".." || part.native().size() > 255 || ++depth > 64)
            throw std::runtime_error("Unsafe offline installer path");
    }
    inventory.add(directory, size, limit);
}

struct Child {
    pid_t pid;
    ~Child() {
        if (pid <= 0) return;
        // Cover cancellation both before and after setsid. The sandbox also
        // kills its PID namespace when its supervisor dies.
        kill(-pid, SIGKILL);
        kill(pid, SIGKILL);
        while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
    }
};

Inventory run(const Package& package, const fs::path& output, Size limit, const Progress& progress) {
    const bool listing = output.empty();
    const auto phase = listing ? "Inspecting offline installer" : "Extracting offline installer";
    report(progress, phase);
    auto args = package.args;
    if (listing) args.insert(args.end(), {"--dir", "/out"});
    else args.insert(args.end(), {"--bind", output.string(), "/out"});
    // Default GOG Galaxy assembly is native. Do not pass --gog: it can
    // delegate additional archives to programs found on PATH.
    args.insert(args.end(), {"--remount-ro", "/", "--chdir", "/out", "--", extractor, "--silent",
        "--no-extract-unknown", "--collisions=error", "--exclude-temp", "--timestamps=none"});
    if (listing) args.push_back("--list-sizes");
    else args.insert(args.end(), {"--extract", "--test"}); // checksum errors must be fatal
    args.push_back("/in/setup.exe");
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    char* const env[] = {nullptr};
    Descriptor input(open("/dev/null", O_RDONLY | O_CLOEXEC));
    int pipe_fds[2];
    if (input.fd < 0 || pipe2(pipe_fds, O_CLOEXEC)) throw std::runtime_error(sandbox_error);
    Descriptor reader(pipe_fds[0]), writer(pipe_fds[1]);
    rlimit file_size{};
    if (getrlimit(RLIMIT_FSIZE, &file_size)) throw std::runtime_error(sandbox_error);
    file_size.rlim_cur = std::min<Size>(limit, file_size.rlim_cur);
    const rlimit no_core{};
    Child child{fork()};
    if (child.pid < 0) throw std::runtime_error(sandbox_error);
    if (!child.pid) {
        if (setsid() < 0 || close_range(3, ~0u, CLOSE_RANGE_CLOEXEC) ||
            dup2(input.fd, STDIN_FILENO) < 0 || dup2(writer.fd, STDOUT_FILENO) < 0 ||
            dup2(writer.fd, STDERR_FILENO) < 0 || fcntl(STDIN_FILENO, F_SETFD, 0) ||
            fcntl(STDERR_FILENO, F_SETFD, 0) || setrlimit(RLIMIT_FSIZE, &file_size) ||
            setrlimit(RLIMIT_CORE, &no_core)) _exit(126);
        for (const auto& file : package.files) if (fcntl(file.fd, F_SETFD, 0)) _exit(126);
        execve(sandbox, argv.data(), env);
        _exit(126);
    }
    close(std::exchange(writer.fd, -1));

    Inventory inventory;
    std::string line;
    using Clock = std::chrono::steady_clock;
    auto checkpoint = Clock::now();
    const auto deadline = checkpoint + std::chrono::minutes(30);
    pollfd channel{reader.fd, POLLIN, 0};
    int status = 0;
    while (child.pid > 0 || channel.fd >= 0) {
        auto now = Clock::now();
        if (now > deadline) throw std::runtime_error("Offline installer extraction timed out");
        if (now - checkpoint >= std::chrono::milliseconds(100)) {
            report(progress, phase);
            checkpoint = now;
        }
        if (poll(&channel, 1, 100) < 0) {
            if (errno == EINTR) continue;
            throw std::runtime_error(sandbox_error);
        }
        if (channel.revents) {
            char buffer[8192];
            auto count = read(reader.fd, buffer, sizeof(buffer));
            if (count < 0 && errno == EINTR) continue;
            if (count < 0) throw std::runtime_error(sandbox_error);
            if (!count) channel.fd = -1;
            for (auto c : std::string_view(buffer, count)) {
                if (c == '\n') {
                    if (!listing) throw std::runtime_error(invalid_setup);
                    listed_entry(line, inventory, limit);
                    line.clear();
                } else {
                    if (line.size() >= 2100) throw std::runtime_error(invalid_setup);
                    line += c;
                }
            }
        }
        if (child.pid > 0) {
            auto result = waitpid(child.pid, &status, WNOHANG);
            if (result < 0 && errno == EINTR) continue;
            if (result) child.pid = -1;
            if (result < 0) throw std::runtime_error(sandbox_error);
        }
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 126) throw std::runtime_error(sandbox_error);
    if (!WIFEXITED(status) || WEXITSTATUS(status) || !line.empty() || (listing && !inventory.files))
        throw std::runtime_error(invalid_setup);
    return inventory;
}
} // namespace

void extract_offline_setup(const fs::path& source, const fs::path& output, Size byte_limit, const Progress& progress) {
    if (!output.is_absolute() || output.native().contains('\0') || fs::exists(fs::symlink_status(output)))
        throw std::runtime_error("Expected a new absolute offline installer output path");
    report(progress, "Looking for offline installer parts");
    Package package(source, progress);
    if (access(sandbox, X_OK) || access(extractor, X_OK)) throw std::runtime_error(sandbox_error);
    const auto expected = run(package, {}, byte_limit, progress);
    if (!fs::create_directory(output)) throw std::runtime_error("Cannot create offline installer output folder");
    try {
        run(package, output, byte_limit, progress);
        Inventory actual;
        for (auto it = fs::recursive_directory_iterator(output); it != fs::recursive_directory_iterator(); ++it) {
            const auto status = it->symlink_status();
            const bool directory = fs::is_directory(status);
            if (it.depth() >= 64 || (!directory && (!fs::is_regular_file(status) || it->hard_link_count() != 1)))
                throw std::runtime_error("Unsafe link or file in offline installer");
            actual.add(directory, directory ? 0 : it->file_size(), byte_limit);
            if (actual.entries % 512 == 0) report(progress, "Checking offline installer files", actual.bytes);
        }
        if (expected.bytes != actual.bytes || expected.files != actual.files) throw std::runtime_error(invalid_setup);
        report(progress, "Checked offline installer files", actual.bytes);
    } catch (...) {
        std::error_code ignored;
        fs::remove_all(output, ignored);
        throw;
    }
}
} // namespace boarder
