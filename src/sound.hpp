#pragma once

#include "config.hpp"
#include "cue_sheet.hpp"
#include "installation.hpp"

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <span>

struct SDL_AudioSpec;
struct SDL_AudioStream;
union SDL_Event;

namespace boarder {
// The encoded payload borrows the input. Each byte is one G.711 sample;
// stereo samples alternate left and right in file order.
struct AuSamples {
    std::uint32_t rate, channels, declared_bytes;
    std::size_t trailing_bytes;
    std::string_view encoded;

    // Consume whole frames into a caller-owned PCM buffer.
    std::span<const std::int16_t> decode(std::span<std::int16_t> output);
};
// Mixer extent: whole frames inside the declared payload, unlike --inspect.
AuSamples read_au(std::string_view bytes);

enum class SoundGroup { effects, voices, music };
struct SoundEntry {
    std::string_view key; // Borrows an installation key, custom filename or numbered disc track.
    SoundGroup group;
    std::string label;
    float volume = 1;
    int music_rate = 0; // No override: use the ADP filename convention.
    bool tracks = false, halfpipe = false;
    bool music_stereo = true;
    CueRange cd_audio{}; // Nonempty only for an explicitly selected BIN/CUE track.
};
// Race lists keep missing songs as empty keys so their positions still count.
// For these slots the label is the configured resource path, if any.
enum class PlaylistUse { browser, race };
std::vector<SoundEntry> music_playlist(const Installation& game, PlaylistUse use);
std::vector<SoundEntry> sound_catalog(const Installation& game);

// User filenames never enter the installation's case-folded resource index.
class MusicDirectory {
public:
    explicit MusicDirectory(const fs::path& folder_or_sheet);
    std::vector<SoundEntry> playlist() const &;
    std::vector<SoundEntry> playlist() const && = delete;
    const fs::path& require(std::string_view filename) const;
    std::size_t skipped() const { return skipped_; }
private:
    struct Song {
        fs::path file;
        CueRange cd_audio{};
    };
    std::map<std::string, Song, std::less<>> files_;
    std::size_t skipped_ = 0;
};

// Playback is opened on the main thread. Keep the UTF-8 name, not an SDL
// instance ID: IDs can change even between two players in the same process.
// An empty name follows the system default. Changes apply on the next open.
inline constexpr auto audio_output_key = "sound/outputDevice";
void set_audio_output(std::string name);
const std::string& audio_output();
std::vector<std::string> audio_outputs();

// Each independent player owns a reference to SDL audio until its last
// device and stream have been released.
struct AudioSubsystem {
    AudioSubsystem();
    ~AudioSubsystem();
    AudioSubsystem(const AudioSubsystem&) = delete;
    AudioSubsystem& operator=(const AudioSubsystem&) = delete;
    void open_device(const SDL_AudioSpec* spec = nullptr);
    void close_device();
    std::uint32_t device() const { return device_; }
    // Only explicitly selected devices need intervention. Move all bound
    // streams together, leaving deliberately detached voices alone.
    bool needs_fallback();
    void use_default(std::span<SDL_AudioStream*> streams);
    void update_output(SDL_AudioStream* stream);
    std::string output_warning;

private:
    static bool watch_device(void* context, SDL_Event* event);
    std::uint32_t device_ = 0;
    bool watching_ = false;
    std::atomic<bool> removed_ = false;
    std::uint64_t retry_after_ = 0;
};
[[noreturn]] void audio_error(const std::string& operation);

enum class AdpLayout;

// One SDL playback stream. Call update regularly until it returns false;
// destroying the player stops immediately. No UI or device waits in update.
class SoundPlayback {
public:
    SoundPlayback(const fs::path& file, SoundGroup group, int music_rate = 0);
    SoundPlayback(const fs::path& file, AdpLayout layout, int music_rate);
    SoundPlayback(const fs::path& file, const SoundEntry& entry);
    ~SoundPlayback();
    bool update(float gain, bool repeat);
    // Installed ADP streams loop the compressed input, not the decoded song.
    bool update_installed_music(float gain);
    // Suspend a started stream. Do not feed it again until resumed.
    void pause(bool paused);
    int rate() const;
    int channels() const;
    std::string_view output_warning() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};

enum class MenuSoundAction { focus, press, type };
struct MenuSoundSample {
    const fs::path* file = nullptr; // Borrows the Installation entry.
    float gain = 1;
    float playback_gain(float master_gain) const;
};

class MenuPageSounds {
public:
    MenuPageSounds() = default;
    MenuPageSounds(const Installation& game, std::span<const Setting> templates);
    MenuSoundSample sample(std::string_view page_template) const;
private:
    std::map<std::string, MenuSoundSample, std::less<>> pages_;
};

class MenuSoundPlayer {
public:
    explicit MenuSoundPlayer(const Installation& game);
    bool play(MenuSoundAction action, float master_gain);
    bool play_page(MenuSoundSample sample, float master_gain);
    std::size_t update(); // Number of voices still playing.
    void stop();
private:
    struct Voice {
        std::optional<SoundPlayback> playback;
        float gain = 1;
        bool play(MenuSoundSample sample, float master_gain);
        bool update();
    };

    static constexpr std::size_t action_count = 3;
    std::array<MenuSoundSample, action_count> actions_;
    std::array<Voice, action_count> action_voices_;
    Voice page_voice_;
};

// Stream a single AU file on the selected device and wait for it to finish.
void play_sound(const fs::path& file);
} // namespace boarder
