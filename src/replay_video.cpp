#include "replay_video.hpp"

#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <algorithm>
#include <cerrno>
#include <climits>
#include <fcntl.h>
#include <stdio.h>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace boarder {
namespace fs = std::filesystem;

struct ReplayVideo::Encoder {
    fs::path output;
    std::size_t frame_bytes;
    QTemporaryDir staging;
    QString movie;
    QProcess process;
    bool has_frame = false;

    Encoder(const fs::path& path, std::size_t bytes)
        : output(fs::absolute(path)), frame_bytes(bytes),
          staging(QFile::decodeName((output.parent_path() / ".replay-XXXXXX").c_str())) {
        if (!staging.isValid())
            throw std::runtime_error("Cannot stage replay video beside " + output.string() + ": " +
                                     staging.errorString().toStdString());
        movie = staging.filePath("video.mkv");
    }

    ~Encoder() {
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished();
        }
    }

    [[noreturn]] void failed() const {
        if (process.state() != QProcess::NotRunning)
            throw std::runtime_error("ffmpeg replay video error: " + process.errorString().toStdString());
        if (process.exitStatus() != QProcess::NormalExit)
            throw std::runtime_error("ffmpeg crashed while encoding replay video");
        throw std::runtime_error("ffmpeg stopped encoding replay video (exit code " +
                                 std::to_string(process.exitCode()) + ")");
    }
};

ReplayVideo::ReplayVideo(const fs::path& output, int width, int height, int fps) {
    if (width <= 0 || height <= 0 || fps <= 0 || width > INT_MAX / 4 / height)
        throw std::invalid_argument("Invalid replay video dimensions or frame rate");
    if (QFile::decodeName(output.extension().c_str()).compare(".mkv", Qt::CaseInsensitive) != 0)
        throw std::invalid_argument("Replay video output must be a .mkv file");
    if (fs::exists(fs::symlink_status(output)))
        throw std::runtime_error("Replay video output already exists: " + output.string());

    encoder_ = std::make_unique<Encoder>(output, width * height * 4);
    auto& process = encoder_->process;
    // Forward diagnostics instead of accumulating child output while rendering.
    process.setProcessChannelMode(QProcess::ForwardedChannels);
    const auto size = QString::number(width) + 'x' + QString::number(height);
    // +bgra rejects format substitution and disables automatic filters. Use an explicit
    // same-size conversion for the RGBA to BGRA channel swap.
    process.start("ffmpeg", {"-nostdin", "-loglevel", "error", "-xerror", "-n", "-filter_threads", "2",
                  "-f", "rawvideo", "-pixel_format", "rgba", "-video_size", size, "-framerate", QString::number(fps),
                  "-i", "pipe:0", "-an", "-vf", "scale=iw:ih", "-c:v", "ffv1", "-pix_fmt", "+bgra",
                  "-threads", "2", "-f", "matroska", encoder_->movie}, QIODevice::WriteOnly);
    if (!process.waitForStarted())
        throw std::runtime_error("Cannot start ffmpeg for replay video (check that ffmpeg is on PATH): " +
                                 process.errorString().toStdString());
}

ReplayVideo::~ReplayVideo() = default;

void ReplayVideo::write(std::span<const std::uint8_t> rgba) {
    // A failed write must cancel the export even if the caller catches the exception.
    auto encoder = std::move(encoder_);
    if (!encoder) throw std::logic_error("Replay video export is closed");
    if (rgba.size() != encoder->frame_bytes)
        throw std::invalid_argument("Wrong RGBA frame size for replay video");

    auto& process = encoder->process;
    while (!rgba.empty()) {
        const auto bytes = std::min<std::size_t>(rgba.size(), 256 * 1024);
        const auto written = process.write(reinterpret_cast<const char*>(rgba.data()), bytes);
        if (written <= 0) encoder->failed();
        rgba = rgba.subspan(written);
        while (process.bytesToWrite() > 0)
            if (!process.waitForBytesWritten()) encoder->failed();
    }
    encoder->has_frame = true;
    encoder_ = std::move(encoder);
}

void ReplayVideo::finish() {
    auto encoder = std::move(encoder_);
    if (!encoder) throw std::logic_error("Replay video export is closed");
    if (!encoder->has_frame) throw std::runtime_error("Cannot export a replay video without frames");
    auto& process = encoder->process;
    process.closeWriteChannel();
    if (!process.waitForFinished() || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        encoder->failed();

    const QFileInfo encoded(encoder->movie);
    if (!encoded.isFile() || encoded.size() == 0)
        throw std::runtime_error("ffmpeg produced no replay video");

    // Publish atomically, even if another writer created the destination during the ride.
    const auto movie = QFile::encodeName(encoder->movie);
    if (::renameat2(AT_FDCWD, movie.constData(), AT_FDCWD, encoder->output.c_str(), RENAME_NOREPLACE) != 0) {
        const int error = errno;
        throw std::system_error(error, std::generic_category(), "Cannot save replay video " + encoder->output.string());
    }
}
} // namespace boarder
