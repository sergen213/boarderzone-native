#include "intro_decoder.hpp"

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>

namespace boarder {
namespace {
int reap(pid_t pid) noexcept {
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    return status;
}
} // namespace

IntroDecoder::IntroDecoder(const std::filesystem::path& file, Stream stream) {
    if (file.native().contains('\0') || !std::filesystem::is_regular_file(file))
        throw std::runtime_error("Cannot open the intro movie as a local file");
    const auto input = "file:" + file.native();
    int pipe_fds[2];
    if (pipe2(pipe_fds, O_CLOEXEC) < 0)
        throw std::system_error(errno, std::generic_category(), "Cannot open the intro decoder pipe");

    posix_spawn_file_actions_t actions;
    int error = posix_spawn_file_actions_init(&actions);
    if (!error) {
        error = posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDOUT_FILENO);
        if (!error) {
            const auto start = [&](auto... output) {
                const char* args[] = {
                    "ffmpeg", "-nostdin", "-loglevel", "error", "-xerror", "-abort_on", "empty_output",
                    "-filter_threads", "1", "-threads", "1", "-hwaccel", "none",
                    "-protocol_whitelist", "file", "-f", "avi", "-i", input.c_str(),
                    output..., "-threads", "1", "pipe:1", nullptr
                };
                return posix_spawnp(&pid_, args[0], &actions, nullptr, const_cast<char* const*>(args), environ);
            };
            if (stream == Stream::video)
                error = start("-map", "0:v:0", "-fps_mode", "passthrough", "-pix_fmt", "bgra", "-f", "rawvideo");
            else
                error = start("-map", "0:a:0", "-c:a", "pcm_s16le", "-f", "s16le");
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    close(pipe_fds[1]);
    if (error) {
        close(pipe_fds[0]);
        throw std::system_error(error, std::generic_category(), "Cannot start ffmpeg to decode the intro movie");
    }
    output_ = pipe_fds[0];
}

IntroDecoder::~IntroDecoder() {
    cancel();
    close(output_);
    if (pid_ > 0) reap(pid_);
}

void IntroDecoder::cancel() noexcept {
    std::lock_guard lock(process_mutex_);
    if (pid_ > 0 && !cancelled_) {
        cancelled_ = true;
        kill(pid_, SIGKILL);
    }
}

std::size_t IntroDecoder::read(std::span<std::uint8_t> bytes) {
    if (pid_ < 0) return 0;
    std::size_t total = 0;
    while (total < bytes.size()) {
        const auto count = ::read(output_, bytes.data() + total, bytes.size() - total);
        if (count < 0) {
            if (errno == EINTR) continue;
            throw std::system_error(errno, std::generic_category(), "Cannot read the intro movie from ffmpeg");
        }
        if (!count) break;
        total += static_cast<std::size_t>(count);
    }

    if (total == bytes.size()) {
        std::lock_guard lock(process_mutex_);
        return cancelled_ ? 0 : total;
    }

    // EOF can precede exit. Keep cancellation possible during the wait, but
    // don't release the PID for reuse until cancel() is excluded by the lock.
    siginfo_t info{};
    while (waitid(P_PID, pid_, &info, WEXITED | WNOWAIT) < 0) {
        if (errno == EINTR) continue;
        throw std::system_error(errno, std::generic_category(), "Cannot wait for the intro decoder");
    }
    std::lock_guard lock(process_mutex_);
    const int status = reap(pid_);
    pid_ = -1;
    if (status < 0) throw std::system_error(errno, std::generic_category(), "Cannot reap the intro decoder");
    if (cancelled_) return 0;
    if (WIFSIGNALED(status))
        throw std::runtime_error("ffmpeg stopped decoding the intro movie (signal " +
                                 std::to_string(WTERMSIG(status)) + ")");
    if (WEXITSTATUS(status) != 0)
        throw std::runtime_error("ffmpeg failed to decode the intro movie (exit code " +
                                 std::to_string(WEXITSTATUS(status)) + ")");
    finished_ = true;
    return total;
}
} // namespace boarder
