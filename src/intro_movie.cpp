#include "intro_movie.hpp"
#include "graphics_menu.hpp"
#include "intro_decoder.hpp"
#include "movie_data.hpp"
#include "sound.hpp"
#include "world_config.hpp"

#include <QPainter>
#include <SDL3/SDL_audio.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>

namespace boarder {
fs::path opening_movie(const Installation& game, const MenuPresentation& menu) {
    if (menu.intro == IntroPreference::skip) return {};
    if (menu.intro == IntroPreference::installed) {
        if (menu.reduce_motion) return {};
        // Display_Config 402307, 40246c, 403225: enabled unless the saved checkbox says otherwise.
        const auto config = game.files().find("saved_data/intro_cfg.txt");
        if (config != game.files().end()) {
            const auto enabled = number(read_settings(config->second), "play_intro", 1);
            if (enabled == 0) return {};
            if (enabled != 1) throw std::runtime_error("Invalid play_intro in Saved_Data/intro_cfg.txt");
        }
    }
    const auto found = game.files().find("data/intro/intro.avi");
    if (found != game.files().end()) return found->second;
    if (menu.intro == IntroPreference::play)
        throw std::runtime_error("Opening movie not found. Import Data/Intro/intro.avi from the game disc.");
    return {}; // Intro_Video 401172: no movie on the supplied RIP.
}

namespace {
using Clock = std::chrono::steady_clock;
using Buffer = std::unique_ptr<std::uint8_t[]>;

// One pending block per stream. Back pressure reaches the decoder through its
// pipe, so a minimized window cannot buffer the 2.4 GB uncompressed movie.
class DecodedTrack {
    IntroDecoder decoder_;
    Buffer block_;
    std::mutex mutex_;
    std::condition_variable free_;
    std::size_t ready_ = 0;
    bool stopping_ = false;
    std::exception_ptr error_;
    std::jthread worker_;

    void decode(std::size_t remaining, std::size_t capacity) try {
        while (remaining) {
            std::unique_lock lock(mutex_);
            free_.wait(lock, [this] { return stopping_ || !ready_; });
            if (stopping_) return;
            lock.unlock();
            const auto size = std::min(remaining, capacity);
            if (decoder_.read({block_.get(), size}) != size) {
                if (!decoder_.finished()) return; // Cancelled while reading.
                throw std::runtime_error("Incomplete intro movie stream");
            }
            remaining -= size;
            if (!remaining) {
                std::uint8_t extra;
                if (decoder_.read({&extra, 1})) throw std::runtime_error("Excess data in intro movie stream");
                if (!decoder_.finished()) return;
            }
            lock.lock();
            ready_ = size;
        }
    } catch (...) {
        std::lock_guard lock(mutex_);
        error_ = std::current_exception();
    }
public:
    DecodedTrack(const fs::path& file, IntroDecoder::Stream stream, std::size_t bytes, std::size_t capacity)
        : decoder_(file, stream), block_(std::make_unique_for_overwrite<std::uint8_t[]>(capacity)),
          worker_([this, bytes, capacity] { decode(bytes, capacity); }) {}
    ~DecodedTrack() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        free_.notify_one();
        decoder_.cancel(); // worker_ joins before the pipe or buffer is destroyed.
    }
    bool consume(auto&& use) {
        std::unique_lock lock(mutex_);
        if (error_) std::rethrow_exception(error_);
        if (!ready_) return false;
        use(block_, ready_);
        ready_ = 0;
        lock.unlock();
        free_.notify_one();
        return true;
    }
};

struct Soundtrack {
    AudioSubsystem audio;
    const SDL_AudioSpec spec;
    std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> stream;
    const std::uint64_t bytes_per_second, total;
    DecodedTrack track;
    std::uint64_t submitted = 0;

    Soundtrack(const fs::path& movie, const IntroFormat& format, float gain)
        : spec{SDL_AUDIO_S16LE, int(format.channels), int(format.sample_rate)},
          stream(SDL_CreateAudioStream(&spec, &spec), SDL_DestroyAudioStream),
          bytes_per_second(format.sample_rate * format.channels * 2), total(format.sample_frames * format.channels * 2),
          track(movie, IntroDecoder::Stream::audio, total, (format.sample_rate / 20) * format.channels * 2) {
        if (!stream) audio_error("Cannot create opening movie stream");
        audio.open_device();
        if (!SDL_PauseAudioDevice(audio.device()) || !SDL_SetAudioStreamGain(stream.get(), gain) ||
            !SDL_BindAudioStream(audio.device(), stream.get())) audio_error("Cannot prepare opening movie sound");
    }
    std::uint64_t played() {
        audio.update_output(stream.get());
        const int queued = SDL_GetAudioStreamQueued(stream.get());
        if (queued < 0) audio_error("Cannot read opening movie clock");
        const auto consumed = submitted - queued;
        if (submitted < total && std::uint64_t(queued) < bytes_per_second / 5) {
            track.consume([&](const Buffer& data, std::size_t size) {
                if (!SDL_PutAudioStreamData(stream.get(), data.get(), int(size))) audio_error("Cannot queue intro audio");
                submitted += size;
                if (submitted == total && !SDL_FlushAudioStream(stream.get())) audio_error("Cannot finish intro audio");
            });
        }
        return consumed;
    }
    bool buffered() const { return submitted >= std::min(total, bytes_per_second / 10); }
};
} // namespace

struct IntroMovie::Playback {
    const IntroFormat format;
    const std::size_t frame_bytes = format.width * format.height * 4;
    DecodedTrack video;
    Buffer picture = std::make_unique_for_overwrite<std::uint8_t[]>(frame_bytes);
    std::optional<Soundtrack> sound;
    unsigned frames = 0;
    Clock::time_point last_frame = Clock::now();
    std::optional<Clock::time_point> start, audio_end;

    Playback(const fs::path& movie, float volume)
        : format(intro_format(movie)), video(movie, IntroDecoder::Stream::video, frame_bytes * format.frames, frame_bytes) {
        if (volume > 0) sound.emplace(movie, format, volume);
    }

    Step advance() {
        const auto now = Clock::now();
        const auto played = sound ? sound->played() : 0;
        if (frames < format.frames && now - last_frame > std::chrono::seconds(5))
            throw std::runtime_error("Opening movie playback stalled");
        if (!start && sound && !sound->buffered()) return Step::waiting;
        // At a decoder underrun the video holds with the audio. Once the last
        // sample drains, time any remaining picture from that instant.
        std::uint64_t elapsed = 0;
        if (sound) {
            elapsed = played * 1000000 / sound->bytes_per_second;
            if (played == sound->total) {
                if (!audio_end) audio_end = now;
                elapsed += std::chrono::duration_cast<std::chrono::microseconds>(now - *audio_end).count();
            }
        } else if (start) elapsed = std::chrono::duration_cast<std::chrono::microseconds>(now - *start).count();
        if (elapsed < std::uint64_t(frames) * format.frame_us) return Step::waiting;
        if (frames == format.frames) {
            if (!sound || audio_end) return Step::finished;
            if (now - last_frame > std::chrono::seconds(5)) throw std::runtime_error("Opening movie audio stalled");
            return Step::waiting;
        }
        if (!video.consume([&](Buffer& next, std::size_t) { picture.swap(next); })) return Step::waiting;
        if (!start) {
            start = now;
            if (sound && !SDL_ResumeAudioDevice(sound->audio.device())) audio_error("Cannot start intro audio");
        }
        last_frame = now;
        ++frames;
        return Step::changed;
    }
};

IntroMovie::IntroMovie(const fs::path& movie, float volume) : playback_(std::make_unique<Playback>(movie, volume)) {}
IntroMovie::~IntroMovie() = default;
IntroMovie::Step IntroMovie::advance() { return playback_->advance(); }

void IntroMovie::draw(QPainter& painter, const QRect& bounds) const {
    painter.fillRect(bounds, Qt::black);
    if (!playback_->frames) return;
    const auto& format = playback_->format;
    const QImage image(playback_->picture.get(), format.width, format.height, QImage::Format_RGB32);
    QRect target(QPoint(), image.size().scaled(bounds.size(), Qt::KeepAspectRatio));
    target.moveCenter(bounds.center());
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(target, image);
}
} // namespace boarder
