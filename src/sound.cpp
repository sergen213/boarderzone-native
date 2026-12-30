#include "sound.hpp"

#include "cd_audio.hpp"
#include "cd_track.hpp"
#include "media_reader.hpp"
#include "music.hpp"
#include "wave_track.hpp"
#include "world_config.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <iostream>
#include <set>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <variant>

namespace boarder {
namespace {
constexpr auto music_config = "data/music/music_config.txt";
constexpr auto menu_config = "data/main_menu/sounds/sound_config.txt";
constexpr auto announcer_lines = "data/snd/announcer/lines.txt";

struct MenuActionSetting {
    struct Fields { const char* label; const char* sound; const char* volume; };
    static constexpr std::array fields{
        Fields{"focused", "focused_sound", "focused_volume"},
        Fields{"pressed", "pressed_sound", "pressed_volume"},
        Fields{"key_pressed", "key_pressed_sound", "key_pressed_volume"},
    };
    static constexpr std::string_view disabled = "<NO>";
    std::string name{disabled};
    float gain = 1;

    bool enabled() const { return name != disabled; }
};

auto menu_action_settings(const Installation& game) {
    std::array<MenuActionSetting, MenuActionSetting::fields.size()> actions;
    const auto config = game.files().find(menu_config);
    if (config == game.files().end()) return actions;
    const auto settings = read_settings(config->second);
    for (std::size_t i = 0; i < actions.size(); ++i) {
        const auto& fields = MenuActionSetting::fields[i];
        actions[i].name = text(settings, fields.sound, MenuActionSetting::disabled);
        actions[i].gain = number(settings, fields.volume, 1);
    }
    return actions;
}

float volume(const Settings& settings, std::string_view field, float fallback) {
    const auto value = number(settings, field, fallback);
    if (value < 0 || value > 1) throw std::runtime_error("Sound volume outside 0–1: " + std::string(field));
    return value;
}

bool flag(const Settings& settings, std::string_view field) {
    const auto value = number(settings, field, 1);
    if (value != 0 && value != 1) throw std::runtime_error("Invalid music flag: " + std::string(field));
    return value == 1;
}

struct Label {
    std::string name;
    float volume = 1;
};
using Labels = std::map<std::string, Label>;

// Unlike the assignment configs, lines.txt is a speech grammar. Index only
// literal clips by their immediately enclosing rule. Do not expand the rules,
// interpret weights, or use any quoted string as a filesystem path.
void announcer_labels(const fs::path& path, Labels& labels) {
    const auto bytes = media::media_bytes(path);
    std::string_view input(bytes), token;
    std::vector<std::string_view> groups;
    unsigned clips = 0;
    while (!input.empty()) {
        if (input.starts_with("//")) {
            input.remove_prefix(std::min(input.size(), input.find('\n')));
        } else if (input.front() == '{') {
            if (groups.size() == 32 || token.empty() || token.size() > 128)
                throw std::runtime_error("Invalid announcer group");
            groups.push_back(token);
            token = {};
            input.remove_prefix(1);
        } else if (input.front() == '}') {
            // Both editions have an unmatched terminator after dirty_act.
            if (!groups.empty()) groups.pop_back();
            token = {};
            input.remove_prefix(1);
        } else if (input.front() == '"') {
            input.remove_prefix(1);
            const auto end = input.find('"');
            if (end == input.npos || !end || end > 255 || groups.empty() || ++clips > 4096)
                throw std::runtime_error("Invalid announcer clip");
            const auto name = input.substr(0, end);
            input.remove_prefix(end + 1);
            if (name.find_first_of("/\\") != name.npos) continue;
            auto& label = labels[resource_key("data/snd/announcer/" + std::string(name))].name;
            if (label.size() < 512) {
                if (!label.empty()) label += ", ";
                label += groups.back();
            }
        } else {
            const auto end = std::min(input.find_first_of(" \t\r\n{};\"/"), input.size());
            if (end) token = input.substr(0, end);
            input.remove_prefix(end ? end : 1);
        }
    }
    if (!groups.empty()) throw std::runtime_error("Unclosed announcer group");
}

bool voice(std::string_view key) {
    if (!key.starts_with("data/snd/")) return false;
    key.remove_prefix(9);
    const auto group = key.substr(0, key.find('/'));
    return group == "announcer" || group == "akiko" || group == "karl" || group == "keith" ||
           group == "mike" || group == "ulrika" || group == "vincent";
}

class EffectTrack {
    const std::string bytes_;
    const AuSamples sound_;
    AuSamples remaining_;
    std::array<std::int16_t, 2048> pcm_;
public:
    explicit EffectTrack(const fs::path& file)
        : bytes_(media::media_bytes(file)), sound_(read_au(bytes_)), remaining_(sound_) {}
    const std::uint32_t rate = sound_.rate, channels = sound_.channels;
    void rewind() { remaining_ = sound_; }
    std::span<const std::int16_t> next() {
        const auto count = std::min<std::size_t>(pcm_.size(), std::max(1u, rate / 8) * channels);
        return remaining_.decode(std::span(pcm_).first(count));
    }
};

bool wave_file(const fs::path& file) {
    return SDL_strcasecmp(file.extension().c_str(), ".wav") == 0;
}

} // namespace

namespace detail {
void WaveTrack::read(void* output, std::size_t bytes) {
    if (!input_.read(static_cast<char*>(output), static_cast<std::streamsize>(bytes)))
        throw std::runtime_error("Cannot read WAV file");
}

template<class T>
T WaveTrack::little() {
    T value;
    read(&value, sizeof(value));
    if constexpr (std::endian::native == std::endian::big) return std::byteswap(value);
    return value;
}

WaveTrack::WaveTrack(const fs::path& file) : input_(file, std::ios::binary) {
    const auto size = fs::file_size(file);
    if (size < 44 || size > 128 * 1024 * 1024)
        throw std::runtime_error("Truncated or oversized WAV file");
    char tag[4];
    read(tag, 4);
    if (std::string_view(tag, 4) != "RIFF" || little<std::uint32_t>() != size - 8)
        throw std::runtime_error("Invalid WAV container");
    read(tag, 4);
    if (std::string_view(tag, 4) != "WAVE") throw std::runtime_error("Not a WAVE file");

    unsigned chunks = 0;
    for (std::uintmax_t offset = 12; offset < size;) {
        if (++chunks > 256 || size - offset < 8) throw std::runtime_error("Invalid WAV chunk header");
        input_.seekg(static_cast<std::streamoff>(offset));
        read(tag, 4);
        const std::string_view chunk(tag, 4);
        const auto bytes = little<std::uint32_t>();
        offset += 8;
        auto extent = std::uintmax_t(bytes) + (bytes & 1);
        if (extent > size - offset) {
            // Some original PCM assets omit the pad after an odd final mono payload.
            if (chunk != "data" || sample_bytes_ != 1 || channels != 1 || bytes != size - offset)
                throw std::runtime_error("Truncated WAV chunk");
            extent = bytes;
        }
        if (chunk == "fmt ") {
            if (rate || (bytes != 16 && bytes != 18) || little<std::uint16_t>() != 1)
                throw std::runtime_error("Expected PCM WAV format");
            channels = little<std::uint16_t>();
            const auto frequency = little<std::uint32_t>();
            const auto byte_rate = little<std::uint32_t>();
            const auto alignment = little<std::uint16_t>();
            const auto bits = little<std::uint16_t>();
            if ((channels != 1 && channels != 2) || (bits != 8 && bits != 16) ||
                frequency < 8000 || frequency > 96000 || alignment != channels * (bits / 8) ||
                byte_rate != frequency * alignment || (bytes == 18 && little<std::uint16_t>() != 0))
                throw std::runtime_error("Expected mono or stereo 8- or 16-bit PCM WAV");
            sample_bytes_ = bits / 8;
            rate = static_cast<int>(frequency);
        } else if (chunk == "data") {
            if (!rate || length_ || !bytes || bytes % (channels * sample_bytes_))
                throw std::runtime_error("Invalid WAV sample data");
            start_ = static_cast<std::uint32_t>(offset);
            length_ = bytes;
        }
        offset += extent;
    }
    if (!length_) throw std::runtime_error("Missing WAV sample data");
    rewind();
}

void WaveTrack::rewind() {
    if (!input_.seekg(start_)) throw std::runtime_error("Cannot rewind WAV file");
    remaining_ = length_;
}

std::span<const std::int16_t> WaveTrack::next() {
    const auto bytes = std::min<std::size_t>(remaining_, pcm_.size() * sample_bytes_);
    if (!bytes) return {};
    read(pcm_.data(), bytes);
    remaining_ -= bytes;
    auto samples = std::span(pcm_).first(bytes / sample_bytes_);
    if (sample_bytes_ == 1) {
        // Expand unsigned WAV bytes in place, from the end to avoid overwriting unread input.
        const auto encoded = std::as_bytes(samples);
        for (auto i = samples.size(); i != 0;) {
            --i;
            samples[i] = static_cast<std::int16_t>((std::to_integer<int>(encoded[i]) - 128) * 256);
        }
    } else if constexpr (std::endian::native == std::endian::big) {
        for (auto& sample : samples) sample = std::byteswap(sample);
    }
    return samples;
}
} // namespace detail

namespace {
using detail::WaveTrack;

using Source = std::variant<EffectTrack, MusicTrack, WaveTrack, detail::CdTrack>;
Source open_source(const fs::path& file, SoundGroup group, int rate, AdpLayout layout = AdpLayout::stereo,
                   CueRange cd_audio = {}) {
    if (group != SoundGroup::music) return Source(std::in_place_type<EffectTrack>, file);
    if (cd_audio.size) return Source(std::in_place_type<detail::CdTrack>, file, cd_audio);
    if (wave_file(file)) return Source(std::in_place_type<WaveTrack>, file);
    return Source(std::in_place_type<MusicTrack>, file, rate, layout);
}
SDL_AudioSpec source_format(const Source& source) {
    return std::visit([](const auto& track) {
        if (track.rate < 1 || track.rate > (std::is_same_v<decltype(track), const WaveTrack&> ? 96000 : 44100))
            throw std::runtime_error("Unsupported playback sample rate");
        return SDL_AudioSpec{SDL_AUDIO_S16, static_cast<int>(track.channels), static_cast<int>(track.rate)};
    }, source);
}
} // namespace

[[noreturn]] void audio_error(const std::string& operation) {
    throw std::runtime_error(operation + ": " + SDL_GetError());
}

AudioSubsystem::AudioSubsystem() {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) audio_error("Cannot initialize SDL audio");
}
AudioSubsystem::~AudioSubsystem() {
    close_device();
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

namespace {
std::string preferred_output;
bool reported_fallback = false;

auto playback_devices() {
    return std::unique_ptr<SDL_AudioDeviceID[], decltype(&SDL_free)>(
        SDL_GetAudioPlaybackDevices(nullptr), SDL_free);
}

// Resolve only at open, while the player's SDL audio reference is live.
// A device can disappear between enumeration and open, or refuse the open.
SDL_AudioDeviceID open_output(const SDL_AudioSpec* spec, std::string& warning) {
    if (!preferred_output.empty()) {
        const auto devices = playback_devices();
        if (!devices) {
            warning = "Cannot list audio outputs: " + std::string(SDL_GetError());
        } else {
            for (auto* id = devices.get(); *id; ++id) {
                const auto* name = SDL_GetAudioDeviceName(*id);
                if (!name || preferred_output != name) continue;
                if (auto result = SDL_OpenAudioDevice(*id, spec)) {
                    reported_fallback = false;
                    warning.clear();
                    return result;
                }
                warning = "Cannot open audio output “" + preferred_output + "”: " + SDL_GetError();
            }
            if (warning.empty()) warning = "Audio output “" + preferred_output + "” is unavailable.";
        }
    }
    auto result = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, spec);
    if (!result) {
        if (!warning.empty()) audio_error(warning + " Cannot open the system default");
        audio_error("Cannot open audio playback");
    }
    if (!warning.empty()) {
        warning += " Using the system default.";
        if (!reported_fallback) std::cerr << warning << '\n';
        reported_fallback = true; // Don't repeat the same warning for every menu cue.
    }
    return result;
}
} // namespace

void set_audio_output(std::string name) {
    preferred_output = std::move(name);
    reported_fallback = false;
}

const std::string& audio_output() { return preferred_output; }

std::vector<std::string> audio_outputs() {
    AudioSubsystem audio;
    const auto devices = playback_devices();
    if (!devices) audio_error("Cannot list audio outputs");
    std::vector<std::string> names;
    for (auto* id = devices.get(); *id; ++id) {
        const auto* name = SDL_GetAudioDeviceName(*id);
        // Identical names share one preference; open the first available match.
        if (name && *name && std::ranges::find(names, name) == names.end()) names.emplace_back(name);
    }
    return names;
}

void AudioSubsystem::open_device(const SDL_AudioSpec* spec) {
    device_ = open_output(spec, output_warning);
    if (!preferred_output.empty() && output_warning.empty()) {
        if (!SDL_AddEventWatch(watch_device, this)) audio_error("Cannot monitor audio output");
        watching_ = true;
    }
}

void AudioSubsystem::close_device() {
    if (watching_) {
        SDL_RemoveEventWatch(watch_device, this);
        watching_ = false;
    }
    if (device_) SDL_CloseAudioDevice(std::exchange(device_, 0));
}

bool AudioSubsystem::watch_device(void* context, SDL_Event* event) {
    // A disconnected named logical device keeps consuming samples silently.
    // Event watches can run on another thread; move streams on the player thread.
    auto& audio = *static_cast<AudioSubsystem*>(context);
    if (event->type == SDL_EVENT_AUDIO_DEVICE_REMOVED && event->adevice.which == audio.device_)
        audio.removed_ = true;
    return true;
}

bool AudioSubsystem::needs_fallback() {
    if (!watching_) return false;
    // SDL delivers pending audio notifications when events are pumped.
    // Standalone playback and Qt previews don't have an SDL video loop.
    if (!SDL_WasInit(SDL_INIT_VIDEO)) SDL_PumpEvents();
    return removed_ && SDL_GetTicks() >= retry_after_;
}

void AudioSubsystem::use_default(std::span<SDL_AudioStream*> streams) {
    const auto replacement = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
    const auto failed = [&] {
        if (!retry_after_) {
            output_warning = "Audio output disconnected. Cannot switch to the system default: " +
                             std::string(SDL_GetError());
            std::cerr << output_warning << '\n';
        }
        // The replacement route may not be ready when the old one disappears.
        retry_after_ = SDL_GetTicks() + 1000;
        if (replacement) SDL_CloseAudioDevice(replacement);
    };
    if (!replacement || (SDL_AudioDevicePaused(device_) && !SDL_PauseAudioDevice(replacement))) {
        failed();
        return;
    }
    if (!streams.empty()) {
        const auto count = static_cast<int>(streams.size());
        SDL_UnbindAudioStreams(streams.data(), count);
        if (!SDL_BindAudioStreams(replacement, streams.data(), count)) {
            failed();
            SDL_BindAudioStreams(device_, streams.data(), count);
            return;
        }
    }
    close_device();
    device_ = replacement;
    output_warning = "Audio output disconnected. Using the system default.";
    if (!reported_fallback) std::cerr << output_warning << '\n';
    reported_fallback = true;
}

void AudioSubsystem::update_output(SDL_AudioStream* stream) {
    if (needs_fallback()) use_default({&stream, 1});
}

std::vector<SoundEntry> music_playlist(const Installation& game, PlaylistUse use) {
    const auto& files = game.files();
    std::vector<SoundEntry> result;
    const auto config = files.find(music_config);
    if (config == files.end()) return result;
    const bool race = use == PlaylistUse::race;
    for (const auto& block : read_settings(config->second)) {
        if (block.name.empty() || resource_key(block.name) != "music") continue;
        if (!block.value.empty()) throw std::runtime_error("Expected a Music block");
        const auto& fields = block.children;
        // Music (G 10108940, EU 101088a0) starts with an empty filename.
        // Registration at 10108ce0 tests only membership, not the filename:
        // an omitted name still takes a draw, and an explicitly listed menu
        // song is ordinary race music, not the front end's half-rate stream.
        const auto* filename = find_setting(fields, "filename");
        auto key = filename ? resource_key(text(*filename)) : std::string{};
        if (filename && !key.ends_with(".adp")) continue;
        const auto file = filename ? files.find(key) : files.end();
        SoundEntry entry{{}, SoundGroup::music, {}};
        entry.halfpipe = flag(fields, "halfpipe");
        entry.tracks = flag(fields, "tracks");
        const auto rate = number(fields, "rate", 44100);
        if (rate < 1 || rate > 44100 || std::trunc(rate) != rate)
            throw std::runtime_error("Invalid music sample rate: " + key);
        entry.music_rate = static_cast<int>(rate);
        // G 10107fa0 passes both flags, but 10107358 selects the ADPCM
        // sample type by stereo alone. is_16_bit does not change decoding.
        flag(fields, "is_16_bit");
        entry.music_stereo = flag(fields, "stereo");
        entry.volume = volume(fields, "volume", 0.065f);
        if (file != files.end()) entry.key = file->first;
        else if (race) entry.label = std::move(key);
        if (!race) {
            if (entry.key.empty()) continue;
            entry.label = text(fields, "track", "");
            const auto author = text(fields, "author", "");
            if (!author.empty()) entry.label += (entry.label.empty() ? "" : " — ") + author;
        }
        result.push_back(std::move(entry));
    }
    return result;
}

std::vector<SoundEntry> sound_catalog(const Installation& game) {
    const auto& files = game.files();
    auto result = music_playlist(game, PlaylistUse::browser);
    std::set<std::string_view> configured;
    for (const auto& entry : result) configured.insert(entry.key);

    Labels labels;
    const auto actions = menu_action_settings(game);
    for (std::size_t i = 0; i < actions.size(); ++i) {
        const auto& action = actions[i];
        if (action.enabled() && !action.name.empty())
            labels[resource_key(action.name)] = {MenuActionSetting::fields[i].label, action.gain};
    }
    if (files.contains(announcer_lines)) announcer_labels(game.require(announcer_lines), labels);
    for (const auto& [key, file] : files) {
        if (key.ends_with(".adp")) {
            if (!configured.contains(key)) result.push_back({key, SoundGroup::music, {}});
        } else if (key.ends_with(".au")) {
            SoundEntry entry{key, voice(key) ? SoundGroup::voices : SoundGroup::effects, {}};
            if (auto label = labels.find(key); label != labels.end()) {
                entry.label = std::move(label->second.name);
                entry.volume = label->second.volume;
            }
            result.push_back(std::move(entry));
        }
    }
    return result;
}

MusicDirectory::MusicDirectory(const fs::path& folder_or_sheet) {
    if (!folder_or_sheet.is_absolute() || folder_or_sheet.native().contains('\0'))
        throw std::runtime_error("Select an existing music folder or CUE sheet.");
    const auto status = fs::symlink_status(folder_or_sheet);
    if (fs::is_regular_file(status) && SDL_strcasecmp(folder_or_sheet.extension().c_str(), ".cue") == 0) {
        for (auto& track : read_cd_audio(folder_or_sheet))
            files_.emplace(std::format("Track {:02}", track.number), Song{std::move(track.file), track.range});
        return;
    }
    if (!fs::is_directory(status))
        throw std::runtime_error("Select an existing music folder or CUE sheet, not a link.");
    const auto root = fs::canonical(folder_or_sheet);
    std::size_t candidates = 0;
    for (const auto& item : fs::directory_iterator(root)) {
        const auto& file = item.path();
        if (!wave_file(file) && SDL_strcasecmp(file.extension().c_str(), ".adp") != 0) continue;
        if (++candidates > 4096) throw std::runtime_error("Choose a folder with at most 4096 ADP or WAV files.");
        const auto name = file.filename();
        // Filenames are also displayed and included in UTF-8 ride reports.
        const char* p = name.c_str();
        bool printable = true;
        while (*p) {
            const auto code = SDL_StepUTF8(&p, nullptr);
            if (code < 32 || code == 127 || code == 0xfffd) {
                printable = false;
                break;
            }
        }
        try {
            if (!printable || !fs::is_regular_file(item.symlink_status())) {
                ++skipped_;
                continue;
            }
            // Probe one block only. Subsequent ADP blocks are checked as played.
            auto source = open_source(file, SoundGroup::music, 0);
            std::visit([](auto& track) { track.next(); }, source);
        } catch (const std::runtime_error&) {
            ++skipped_;
            continue;
        }
        files_.emplace(name.native(), Song{file});
    }
    if (files_.empty()) throw std::runtime_error("No playable stereo ADP or 8- or 16-bit PCM WAV files in this folder.");
}

std::vector<SoundEntry> MusicDirectory::playlist() const & {
    std::vector<SoundEntry> songs;
    songs.reserve(files_.size());
    for (const auto& [name, song] : files_) {
        // Match the supplied disc songs' mix, not the fallback for missing config fields.
        if (song.cd_audio.size) {
            const auto seconds = song.cd_audio.size / (2352 * 75);
            songs.push_back({name, SoundGroup::music, std::format("CD audio · {}:{:02}", seconds / 60, seconds % 60),
                             .3f, 44100, true, true, true, song.cd_audio});
        } else {
            songs.push_back({name, SoundGroup::music, wave_file(song.file) ? "PCM WAV" : "Stereo ADP",
                             .3f, 0, true, true});
        }
    }
    return songs;
}

const fs::path& MusicDirectory::require(std::string_view filename) const {
    const auto found = files_.find(filename);
    if (found == files_.end() || !fs::is_regular_file(fs::symlink_status(found->second.file)) ||
        fs::canonical(found->second.file) != found->second.file)
        throw std::runtime_error("Custom music file missing or replaced by a link");
    return found->second.file;
}

struct SoundPlayback::State {
    Source source;
    const SDL_AudioSpec spec;
    // A decoder's PCM buffer survives EOF but is reused on the next read.
    std::span<const std::int16_t> first = next();
    std::vector<std::int16_t> short_loop;
    AudioSubsystem audio;
    std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> stream;
    float gain = 1;
    bool started = false, flushed = false;
    Uint64 finish = 0, last_progress = 0;
    int last_pending = 0;

    State(const fs::path& file, SoundGroup group, int rate, AdpLayout layout = AdpLayout::stereo,
          CueRange cd_audio = {})
        : source(open_source(file, group, rate, layout, cd_audio)),
          spec(source_format(source)),
          stream(SDL_CreateAudioStream(&spec, &spec), SDL_DestroyAudioStream) {
        if (!stream) audio_error("Cannot create audio stream");
        // The single-call SDL_OpenAudioDeviceStream forbids rebinding.
        audio.open_device(&spec);
        if (!SDL_PauseAudioDevice(audio.device()) || !SDL_BindAudioStream(audio.device(), stream.get()))
            audio_error("Cannot prepare audio playback");
        if (!SDL_PutAudioStreamData(stream.get(), first.data(), static_cast<int>(first.size_bytes())))
            audio_error("Cannot queue audio");
    }

    std::span<const std::int16_t> next() {
        return std::visit([](auto& track) { return track.next(); }, source);
    }

    enum class Loop { none, file, installed };

    void rewind(Loop loop) {
        if (loop == Loop::installed) std::get<MusicTrack>(source).wrap_stream();
        else std::visit([](auto& track) { track.rewind(); }, source);
        flushed = false;
        finish = 0;
    }

    static constexpr int refill_blocks = 16;

    std::span<const std::int16_t> refill(Loop loop, int target) {
        if (loop != Loop::none && !short_loop.empty()) return short_loop;
        const auto block = next();
        if (!block.empty()) {
            first = {};
            return block;
        }
        if (loop == Loop::none) return {};

        // A whole song can be as short as one stereo frame. Tile complete
        // cycles once if even 16 reads wouldn't fill the playback queue.
        if (!first.empty() && first.size_bytes() * refill_blocks <= std::size_t(target)) {
            // With a short final ADP block, the repeated cycle can be
            // different from the intro. Tile only the repeated samples.
            if (loop == Loop::installed) {
                rewind(loop);
                first = next();
                if (first.size_bytes() * refill_blocks > std::size_t(target)) return first;
            }
            const auto copies = 1 + target / (first.size_bytes() * refill_blocks);
            short_loop.reserve(copies * first.size());
            for (std::size_t i = 0; i < copies; ++i)
                short_loop.insert(short_loop.end(), first.begin(), first.end());
            return short_loop;
        }
        rewind(loop);
        return next();
    }

    bool update(float volume, Loop loop) {
        auto* output = stream.get();
        audio.update_output(output);
        if (volume != gain) {
            if (!SDL_SetAudioStreamGain(output, volume)) audio_error("Cannot adjust audio volume");
            gain = volume;
        }
        if (loop != Loop::none && flushed) rewind(loop);
        const auto now = SDL_GetTicks();
        if (finish) return now < finish;
        // Source bytes measure the queue while feeding; converted bytes
        // include the last samples held by the resampler after flushing.
        int pending = flushed ? SDL_GetAudioStreamAvailable(output) : SDL_GetAudioStreamQueued(output);
        if (pending < 0) audio_error("Cannot query audio stream");
        if (pending != last_pending || !started) last_progress = now;
        else if (pending && now - last_progress > 5000) throw std::runtime_error("Audio device did not drain");
        if (flushed) {
            last_pending = pending;
            if (pending) return true;
            // An empty stream doesn't mean the device has played the last buffer.
            SDL_AudioSpec device;
            int frames;
            if (!SDL_GetAudioDeviceFormat(audio.device(), &device, &frames))
                audio_error("Cannot query playback device");
            finish = now + (2000ULL * frames + device.freq - 1) / device.freq;
            return true;
        }

        const int target = spec.freq * spec.channels * int(sizeof(std::int16_t)) / 4;
        for (int block = 0; block < refill_blocks && pending <= target; ++block) {
            const auto samples = refill(loop, target);
            if (samples.empty()) {
                if (!SDL_FlushAudioStream(output)) audio_error("Cannot flush audio stream");
                flushed = true;
                break;
            }
            const auto bytes = static_cast<int>(samples.size_bytes());
            if (!SDL_PutAudioStreamData(output, samples.data(), bytes)) audio_error("Cannot queue audio");
            pending += bytes;
            last_progress = now;
        }
        // Compare against the bytes provided, not the amount left before
        // refill. Two long UI frames can both drain down to the same small
        // resampler tail even while playback is progressing normally.
        // After flush the next reading switches to converted bytes.
        last_pending = flushed ? 0 : pending;
        if (!started) {
            if (!SDL_ResumeAudioDevice(audio.device())) audio_error("Cannot start playback");
            started = true;
        }
        return true;
    }
};

SoundPlayback::SoundPlayback(const fs::path& file, SoundGroup group, int music_rate)
    : state_(std::make_unique<State>(file, group, music_rate)) {}
SoundPlayback::SoundPlayback(const fs::path& file, AdpLayout layout, int music_rate)
    : state_(std::make_unique<State>(file, SoundGroup::music, music_rate, layout)) {}
SoundPlayback::SoundPlayback(const fs::path& file, const SoundEntry& entry)
    : state_(std::make_unique<State>(file, entry.group, entry.music_rate,
                                    entry.music_stereo ? AdpLayout::stereo : AdpLayout::mono, entry.cd_audio)) {}
SoundPlayback::~SoundPlayback() = default;
bool SoundPlayback::update(float gain, bool repeat) {
    return state_->update(gain, repeat ? State::Loop::file : State::Loop::none);
}
bool SoundPlayback::update_installed_music(float gain) { return state_->update(gain, State::Loop::installed); }

float MenuSoundSample::playback_gain(float master_gain) const {
    // The sample handle multiplies the two floats before truncating to a
    // 1/64 step. Don't round a quiet cue up to the first step in float.
    constexpr double steps = 64;
    const double scaled = static_cast<double>(master_gain) * gain * steps;
    return static_cast<float>(std::trunc(scaled) / steps);
}

MenuPageSounds::MenuPageSounds(const Installation& game, std::span<const Setting> templates) {
    std::array<std::pair<std::string, MenuSoundSample>, 8> samples;
    auto end = samples.begin();
    for (const auto& page : templates) {
        // A full original cache rejects another registration even if it would add nothing.
        if (end == samples.end()) throw std::runtime_error("Too many menu page sounds (maximum 8)");
        auto name = text(page.children, "sound", "");
        if (name.empty()) continue;
        const auto sample = std::find_if(samples.begin(), end, [&](const auto& entry) { return entry.first == name; });
        if (sample == end) {
            const auto* file = &game.require(name);
            *end++ = {std::move(name), MenuSoundSample{file, number(page.children, "sound_volume", 1)}};
        }
        pages_.try_emplace(resource_key(page.name), sample->second);
    }
}

MenuSoundSample MenuPageSounds::sample(std::string_view page_template) const {
    const auto it = pages_.find(page_template);
    return it == pages_.end() ? MenuSoundSample{} : it->second;
}

MenuSoundPlayer::MenuSoundPlayer(const Installation& game) {
    static_assert(MenuActionSetting::fields.size() == action_count);
    const auto settings = menu_action_settings(game);
    for (std::size_t i = 0; i < settings.size(); ++i) {
        const auto& cue = settings[i];
        if (cue.enabled()) actions_[i] = {&game.require(cue.name), cue.gain};
    }
}

bool MenuSoundPlayer::Voice::play(MenuSoundSample sample, float master_gain) {
    if (!sample.file) return false;
    playback.emplace(*sample.file, SoundGroup::effects);
    gain = sample.playback_gain(master_gain);
    return true;
}

bool MenuSoundPlayer::Voice::update() {
    if (!playback) return false;
    try {
        if (playback->update(gain, false)) return true;
    } catch (const std::exception&) {
        playback.reset();
        throw;
    }
    playback.reset();
    return false;
}

bool MenuSoundPlayer::play(MenuSoundAction action, float master_gain) {
    const auto index = static_cast<std::size_t>(action);
    return action_voices_[index].play(actions_[index], master_gain);
}

bool MenuSoundPlayer::play_page(MenuSoundSample sample, float master_gain) {
    return page_voice_.play(sample, master_gain);
}

std::size_t MenuSoundPlayer::update() {
    std::size_t playing = page_voice_.update();
    for (auto& voice : action_voices_) playing += voice.update();
    return playing;
}

void MenuSoundPlayer::stop() {
    page_voice_.playback.reset();
    for (auto& voice : action_voices_) voice.playback.reset();
}

void SoundPlayback::pause(bool paused) {
    state_->audio.update_output(state_->stream.get());
    const auto device = state_->audio.device();
    if (!(paused ? SDL_PauseAudioDevice(device) : SDL_ResumeAudioDevice(device)))
        audio_error("Cannot pause or resume audio");
    if (!paused) state_->last_progress = SDL_GetTicks();
}
int SoundPlayback::rate() const { return state_->spec.freq; }
int SoundPlayback::channels() const { return state_->spec.channels; }
std::string_view SoundPlayback::output_warning() const { return state_->audio.output_warning; }

namespace {
void play_once(const fs::path& file, SoundGroup group) {
    SoundPlayback playback(file, group);
    while (playback.update(1, false)) SDL_Delay(5);
}
} // namespace

void play_music(const fs::path& path) { play_once(path, SoundGroup::music); }
void play_sound(const fs::path& file) { play_once(file, SoundGroup::effects); }
} // namespace boarder
