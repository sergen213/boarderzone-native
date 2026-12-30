#include "downhill_sound.hpp"
#include "live_ride.hpp"
#include "media_reader.hpp"
#include "path_report.hpp"
#include "ride_audio.hpp"
#include "ride_forces.hpp"
#include "ride_sound_event.hpp"
#include "sound.hpp"
#include "sound_bounds.hpp"
#include "world_config.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <vector>

namespace boarder {
namespace {
using Stream = std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)>;

std::size_t sample_channel_count(const Installation& game) {
    // Hosts US 4529f9 / EU 4529e9. Stream channels are reserved separately.
    constexpr unsigned defaults = 16;
    const auto config = game.files().find("data/sound_config.txt");
    if (config == game.files().end()) return defaults;
    const float count = number(read_settings(config->second), "sample_channel_num", defaults);
    // HMG_Sound 10002c05 reserves index 0xffff for a failed allocation.
    if (!(count >= 0 && count <= 0xffff && std::trunc(count) == count))
        throw std::runtime_error("Invalid sample_channel_num");
    return static_cast<std::size_t>(count);
}

struct SampleChannel;
using SamplePool = std::vector<SampleChannel*>;
enum class ReplacementOrder { stop_then_select, select_then_stop };
enum class InitialMix { current, next_rider_dispatch };

// The pool has a fixed size and outlives all voices. Only the game thread
// changes its slots. A stolen voice loses its stream, not its trigger timer.
struct SampleChannel {
    SampleChannel** slot = nullptr;
    unsigned priority = 0;
    std::atomic<bool> flushed = false;
    Stream stream{nullptr, SDL_DestroyAudioStream};
    Stream resampler{nullptr, SDL_DestroyAudioStream}; // Rider PCM before live gain and pan.

    ~SampleChannel() { stop(); }

    void stop() {
        stream.reset(); // Its callback can still be pulling from the resampler.
        resampler.reset();
        if (slot) {
            *slot = nullptr;
            slot = nullptr;
        }
    }

    bool playing() const {
        // Flushing the resampler does not mean its tail has been consumed.
        return stream && (!flushed || SDL_GetAudioStreamAvailable(stream.get()) != 0);
    }

    bool open(SamplePool& pool, unsigned request, const SDL_AudioSpec& spec,
              ReplacementOrder order = ReplacementOrder::stop_then_select) {
        if (order == ReplacementOrder::stop_then_select) stop();
        // HMG_Sound 10002b9a..10002c21: the first free or finished slot
        // beats any active candidate. Keep the earliest lowest eligible tie.
        SampleChannel** best = nullptr;
        for (auto& current : pool) {
            if (!current || !current->playing()) {
                best = &current;
                break;
            }
            if (current->priority <= request && (!best || current->priority < (*best)->priority))
                best = &current;
        }
        if (order == ReplacementOrder::select_then_stop) stop();
        if (!best) return false;
        if (*best) (*best)->stop();
        stream.reset(SDL_CreateAudioStream(&spec, &spec));
        if (!stream) audio_error("Cannot create downhill sample stream");
        priority = request;
        flushed = false;
        slot = best;
        *slot = this;
        return true;
    }
};

// A subsequent request in the same dispatch can steal an earlier start.
// Collect the surviving streams only after all requests have been made.
template<std::size_t N>
void bind_samples(SDL_AudioDeviceID device, SampleChannel* (&starts)[N], std::size_t pending = N) {
    SDL_AudioStream* streams[N];
    int count = 0;
    for (const auto* channel : std::span(starts).first(pending))
        if (channel->stream) streams[count++] = channel->stream.get();
    if (count && !SDL_BindAudioStreams(device, streams, count)) audio_error("Cannot start downhill playback");
}

struct Sample {
    std::unique_ptr<std::int16_t[]> storage;
    std::span<const std::int16_t> pcm;
    int channels, rate;

    explicit Sample(const fs::path& file) {
        const auto bytes = media::media_bytes(file);
        auto au = read_au(bytes);
        if (au.rate > 44100) throw std::runtime_error("Unsupported playback sample rate");
        channels = static_cast<int>(au.channels);
        rate = static_cast<int>(au.rate);
        storage = std::make_unique_for_overwrite<std::int16_t[]>(au.encoded.size());
        pcm = au.decode({storage.get(), au.encoded.size()});
    }
};

// HMG_Sound Sample::Play_Handle 10001aa8..10001abe and 10001ba6..10001bb7
// truncate the volume (after master gain) and signed pan to 64 steps.
float channel_steps(double value) { return float(std::trunc(value * 64) / 64); }

float channel_gain(float volume, float master) {
    return channel_steps(double(std::clamp(volume, 0.f, 1.f)) * master);
}

int playback_rate(const Sample& clip, float base_rate) {
    // HMG_Sound Source::Set_Base_Rate 10004640: multiply the AU
    // default rate, then _ftol (truncate) before assigning the channel.
    const double rate = clip.rate * double(base_rate);
    if (!(rate >= 0 && rate <= std::numeric_limits<int>::max()))
        throw std::runtime_error("Invalid downhill playback rate");
    return static_cast<int>(rate);
}

std::size_t feed_frames(int needed, std::size_t frame_bytes) {
    // SDL 3.4 withholds up to seven input frames for its resampling filter
    // until flush. The first Get callback asks only for the nominal count;
    // leave a small margin or the end of the first device buffer is silent.
    // Subsequent requests already subtract any available queued output.
    constexpr std::size_t lookahead = 8;
    return (needed + frame_bytes - 1) / frame_bytes + lookahead;
}

struct StereoGain {
    float left, right;
};

struct SourceMix {
    double divisor = 1;
    float floor = 0, pan = 0;
    double listener_speed = 1, source_speed = 1;

    // HMG_Sound 10004935..10004974 scales before dividing, truncates
    // the rate to integer Hz and enforces a minimum of 200 Hz.
    double rate(int nominal) const {
        if (source_speed <= 0 || listener_speed == source_speed) return std::max(200, nominal);
        return std::max(200., std::trunc(nominal * listener_speed / source_speed));
    }

    StereoGain gains(float volume, float master) const {
        // Source::Set_Base_Volume caps before attenuation. Source::Update
        // stores the attenuated float before the play handle applies master.
        const double base = std::min(volume, 1.f);
        const float gain = channel_gain(float(base / divisor + base * floor), master);
        return {gain * std::min(1.f, 1 - pan), gain * std::min(1.f, 1 + pan)};
    }
};

struct RiderBus {
    SourceMix mix; // Game thread only; the callback receives a stereo pair.
    std::atomic<bool> failed = false;
};

struct Listener {
    glm::vec3 eye, right, velocity;

    SourceMix position(glm::vec3 source, glm::vec3 source_velocity, bool attenuate) const {
        // HMG_Sound 1000480f..10004882: X is stored before squaring,
        // Y and Z after subtraction stay wide for the distance only.
        const float x = source.x - eye.x;
        const double y = double(source.y) - eye.y, z = double(source.z) - eye.z;
        const float squared = float(double(x) * x + z * z + y * y);
        const float inverse = squared > 0 ? float(ride_inverse_root(squared)) : 0;
        const auto radial = [&](glm::vec3 axis) {
            return (double(float(z)) * axis.z + double(float(y)) * axis.y + double(x) * axis.x) * inverse;
        };
        const double side = std::clamp(radial(right), -1., 1.);
        constexpr double sound_speed = 331.45f;
        return {attenuate ? double(.075f) * squared + .1f : 1., 0,
                channel_steps(float(side * side * side)), sound_speed + radial(velocity),
                sound_speed + radial(source_velocity)};
    }
};

// HMG_Sound 100049ca, 10001a70 and 10010a30 change gain on a live voice:
// apply gain and pan as frames reach the mixer, not to queued resampler input.
struct RiderVoice {
    RiderBus* bus = nullptr;
    const Sample* clip = nullptr;
    std::span<const std::int16_t> remaining;
    bool repeat = false;
    int nominal_rate = 0;
    float ratio = 1;
    float volume = 0, master = 1;
    std::atomic<StereoGain> gains{};
    SampleChannel channel;

    void update_gain(float output) {
        if (channel.stream) gains.store(bus->mix.gains(volume, output));
    }

    void update_mix(float output) {
        if (!channel.stream || channel.flushed) return;
        update_gain(output);
        const double hz = bus->mix.rate(nominal_rate);
        const auto next = std::clamp(static_cast<float>(hz / std::max(200, nominal_rate)), .01f, 100.f);
        if (next == ratio) return;
        if (!SDL_SetAudioStreamFrequencyRatio(channel.resampler.get(), next)) audio_error("Cannot retune rider sound");
        ratio = next;
    }

    bool start(SamplePool& pool, const SDL_AudioSpec& mix_spec, RiderBus& target, const Sample& sample,
               float gain, float rate, bool loop, float output,
               ReplacementOrder order = ReplacementOrder::stop_then_select, unsigned priority = 0,
               InitialMix initial = InitialMix::current) {
        nominal_rate = playback_rate(sample, rate);
        if (!channel.open(pool, priority, mix_spec, order)) return false;
        const SDL_AudioSpec source{SDL_AUDIO_S16, sample.channels, std::max(200, nominal_rate)};
        channel.resampler.reset(SDL_CreateAudioStream(&source, &mix_spec));
        if (!channel.resampler) audio_error("Cannot create rider resampler");
        bus = &target;
        clip = &sample;
        remaining = sample.pcm;
        repeat = loop;
        volume = gain;
        master = output;
        ratio = 1;
        if (initial == InitialMix::next_rider_dispatch) gains.store({});
        else update_mix(output);
        if (!SDL_SetAudioStreamGetCallback(channel.resampler.get(), feed, this) ||
            !SDL_SetAudioStreamGetCallback(channel.stream.get(), mix, this))
            audio_error("Cannot feed rider sound");
        return true;
    }

    static void SDLCALL feed(void* context, SDL_AudioStream* stream, int needed, int) {
        auto& voice = *static_cast<RiderVoice*>(context);
        if (needed <= 0 || voice.remaining.empty()) return;
        const auto frame_bytes = voice.clip->channels * sizeof(std::int16_t);
        auto samples = feed_frames(needed, frame_bytes) * voice.clip->channels;
        while (samples) {
            const auto count = std::min(samples, voice.remaining.size());
            if (!SDL_PutAudioStreamData(stream, voice.remaining.data(), static_cast<int>(count * sizeof(std::int16_t)))) {
                voice.bus->failed = true;
                return;
            }
            samples -= count;
            voice.remaining = voice.remaining.subspan(count);
            if (voice.remaining.empty()) {
                if (!voice.repeat) {
                    if (!SDL_FlushAudioStream(stream)) voice.bus->failed = true;
                    return;
                }
                voice.remaining = voice.clip->pcm;
            }
        }
    }

    static void SDLCALL mix(void* context, SDL_AudioStream* stream, int needed, int) {
        auto& voice = *static_cast<RiderVoice*>(context);
        if (needed <= 0 || voice.channel.flushed) return;
        auto* raw = voice.channel.resampler.get();
        const auto [left, right] = voice.gains.load();
        float buffer[512 * 2];
        while (needed > 0) {
            const int bytes = SDL_GetAudioStreamData(raw, buffer, std::min(needed, int(sizeof(buffer))));
            if (bytes < 0) {
                voice.bus->failed = true;
                return;
            }
            if (!bytes) break;
            for (std::size_t i = 0; i < bytes / sizeof(float); i += 2) {
                buffer[i] *= left;
                buffer[i + 1] *= right;
            }
            if (!SDL_PutAudioStreamData(stream, buffer, bytes)) {
                voice.bus->failed = true;
                return;
            }
            needed -= bytes;
        }
        if (voice.remaining.empty() && SDL_GetAudioStreamAvailable(raw) == 0) {
            if (!SDL_FlushAudioStream(stream)) voice.bus->failed = true;
            voice.channel.flushed = true;
        }
    }
};

struct RiderChannels {
    RiderBus board, speech;
    RiderVoice riding, canting, line;
    // G 100a194f/195f and 100a1a3e/1a91: distinct simultaneous shots.
    RiderVoice jump, landing, crunch, full_stop;

    void position(const Listener& listener, glm::vec3 origin, glm::vec3 velocity, float floor, float effects_gain) {
        speech.mix = listener.position(origin, velocity, true);
        board.mix = speech.mix;
        board.mix.floor = floor;
        for (auto* voice : {&riding, &canting, &jump, &landing, &crunch, &full_stop})
            voice->update_mix(effects_gain);
        line.update_mix(line.master);
    }

    void stop_board() {
        for (auto* voice : {&riding, &canting, &jump, &landing, &crunch, &full_stop})
            voice->channel.stop();
    }

    void stop() {
        stop_board();
        line.channel.stop();
        for (auto* bus : {&board, &speech}) {
            bus->mix = {};
            bus->failed = false;
        }
    }
};

struct StationaryVoice {
    RiderBus bus;
    RiderVoice voice;
    glm::vec3 position{};
    std::uint64_t started = 0;

    void observe(const Listener& listener, const std::optional<glm::vec3>& previous_eye, bool attenuate,
                 float effects_gain) {
        if (!voice.channel.stream) return;
        if (placement_in_sound_range(listener.eye, position)) {
            if (!voice.channel.flushed) {
                bus.mix = listener.position(position, {}, attenuate);
                voice.update_mix(effects_gain);
            }
        } else if (previous_eye && placement_in_sound_range(*previous_eye, position)) {
            voice.channel.stop(); // The trigger timer belongs to the placement.
        }
    }
};

struct Loop {
    std::span<const std::byte> clip, remaining;
    std::size_t frame_bytes = 0;
    std::atomic<bool> failed = false;
    SampleChannel channel;

    void attach(std::span<const std::byte> pcm, std::size_t frame_size) {
        clip = remaining = pcm;
        frame_bytes = frame_size;
        if (!SDL_SetAudioStreamGetCallback(channel.stream.get(), feed, this)) audio_error("Cannot feed downhill loop");
    }

    void stop() {
        channel.stop();
        failed = false;
    }

    // SDL consumes at the device clock, independently of the observer clock.
    // Do not flush at the wrap: the resampler needs samples on both sides.
    static void SDLCALL feed(void* context, SDL_AudioStream* stream, int needed, int) {
        if (needed <= 0) return;
        auto& loop = *static_cast<Loop*>(context);
        const auto frame_bytes = loop.frame_bytes;
        auto bytes = feed_frames(needed, frame_bytes) * frame_bytes;
        while (bytes) {
            const auto count = std::min(loop.remaining.size(), bytes);
            if (!SDL_PutAudioStreamData(stream, loop.remaining.data(), static_cast<int>(count))) {
                loop.failed = true;
                return;
            }
            bytes -= count;
            loop.remaining = loop.remaining.subspan(count);
            if (loop.remaining.empty()) loop.remaining = loop.clip;
        }
    }
};

struct WindVoice {
    SDL_AudioSpec spec{};
    std::unique_ptr<Uint8, decltype(&SDL_free)> pcm{nullptr, SDL_free};
    Uint32 bytes = 0;
    Loop loop;

    explicit WindVoice(const fs::path& file) {
        Uint8* data = nullptr;
        if (!SDL_LoadWAV(file.c_str(), &spec, &data, &bytes)) audio_error("Cannot load " + file.string());
        pcm.reset(data);
        const auto frame = SDL_AUDIO_FRAMESIZE(spec);
        if (!frame || !bytes || bytes % frame) throw std::runtime_error("Invalid wind loop: " + file.string());
    }

    void start(SamplePool& pool) {
        // G US 1010fe4d/fef3, EU 1010fdad/fe53: priority 900.
        if (!loop.channel.open(pool, 900, spec)) return;
        volume(0, 1);
        loop.attach(std::as_bytes(std::span(pcm.get(), bytes)), SDL_AUDIO_FRAMESIZE(spec));
    }

    void volume(float gain, float output) {
        if (!loop.channel.stream) return;
        if (loop.failed) throw std::runtime_error("Cannot queue wind loop");
        // The sample handle quantizes after the master, without a unity cap.
        const float mixed = channel_steps(double(gain) * output);
        if (!SDL_SetAudioStreamGain(loop.channel.stream.get(), std::max(0.f, mixed)))
            audio_error("Cannot set wind volume");
    }
};

struct WindCurve {
    float minimum, maximum, height_factor, speed_factor;

    WindCurve(const Settings& fields, const std::string& prefix)
        : minimum(number(fields, prefix + "vol_min", 0)), maximum(number(fields, prefix + "vol_max", 0)),
          height_factor(number(fields, prefix + "h_vol_fact", 0)), speed_factor(number(fields, prefix + "v_vol_fact", 0)) {}

    float advance(float gain, double height, float speed, float inertia) const {
        const double weighted = height * height_factor + double(speed) * speed_factor;
        const double target = std::min(std::max(weighted, double(minimum)), double(maximum));
        return static_cast<float>(gain * (1.0 - inertia) + target * inertia);
    }
};

struct Wind {
    WindVoice hum, whistle;
    float inertia;
    WindCurve ride_hum, ride_whistle, camera_hum, camera_whistle;
    std::optional<glm::vec3> previous;
    WindGains gains;

    Wind(const fs::path& hum_file, const fs::path& whistle_file, const Settings& fields)
        : hum(hum_file), whistle(whistle_file), inertia(number(fields, "sound_inertia", 0)),
          ride_hum(fields, "humm_"), ride_whistle(fields, "whistle_"), camera_hum(fields, "camera_humm_"),
          camera_whistle(fields, "camera_whistle_") {}

    bool owns(const SampleChannel* channel) const {
        return channel == &hum.loop.channel || channel == &whistle.loop.channel;
    }

    void start(SDL_AudioDeviceID device, SamplePool& pool) {
        // G US 100e0c39 / EU 100e0b99: start both loops silent during
        // course initialization, before any observer update.
        hum.start(pool);
        whistle.start(pool);
        SampleChannel* starts[]{&hum.loop.channel, &whistle.loop.channel};
        bind_samples(device, starts);
    }

    WindGains update(glm::vec3 eye, double surface, bool camera, float output) {
        // G US 1011019c / EU 101100fc: HTL 100054a0 keeps the differences
        // and the Z, Y, X sum live until the squared distance is stored.
        // Rejected jumps still become the next baseline.
        const auto delta = previous ? glm::dvec3(eye) - glm::dvec3(*previous) : glm::dvec3{};
        previous = eye;
        const float squared = float(delta.z * delta.z + delta.y * delta.y + delta.x * delta.x);
        const float speed = squared > 1 ? 0.f : static_cast<float>(100 * std::sqrt(double(squared)));
        // G US 10110201 / EU 10110161: hum uses the live difference;
        // whistle reloads the stored float.
        const double height = surface - eye.y;
        gains.hum = (camera ? camera_hum : ride_hum).advance(gains.hum, height, speed, inertia);
        gains.whistle = (camera ? camera_whistle : ride_whistle).advance(gains.whistle, float(height), speed, inertia);
        hum.volume(gains.hum, output);
        whistle.volume(gains.whistle, output);
        return gains;
    }

    void stop() {
        hum.loop.stop();
        whistle.loop.stop();
        previous.reset();
        gains = {};
    }
};

std::uint64_t system_milliseconds() { return SDL_GetTicks(); }
} // namespace

struct DownhillSound::State {
    const Installation& game;
    AudioSubsystem audio;
    std::map<std::string, Sample, std::less<>> samples;
    std::set<std::string, std::less<>> unavailable;
    const float player_floor;
    float effects_gain = 1;
    std::optional<Listener> listener;
    std::optional<glm::vec3> last_dispatch_eye;
    SamplePool channels;
    std::vector<RiderChannels> riders; // Fixed during a round; callbacks retain slot addresses.
    std::optional<Wind> wind;
    std::optional<Sample> beep;
    std::map<std::size_t, StationaryVoice> collisions, gates;
    Milliseconds milliseconds;
    std::uint64_t race_start;
    SDL_AudioSpec sample_mix{SDL_AUDIO_F32, 2, 0};
    bool network_paused = false;

    State(const Installation& installation, Milliseconds clock, float floor, std::size_t count)
        : game(installation), player_floor(floor), channels(sample_channel_count(game)), riders(count),
          milliseconds(clock ? clock : system_milliseconds), race_start(milliseconds()) {
        if (!count) throw std::invalid_argument("A sound field needs a listener's rider");
        try {
            const auto& hum = game.require("data/snd/wind_humm.wav");
            const auto& whistle = game.require("data/snd/wind_whistle.wav");
            const auto classes = read_settings(game.require("data/general/object_classes.txt"));
            wind.emplace(hum, whistle, block(classes, "Wind_Sound"));
        } catch (const std::runtime_error& error) {
            std::cerr << "Wind audio unavailable: " << error.what() << '\n';
        }
        try {
            beep.emplace(game.require("data/snd/beep.au"));
        } catch (const std::runtime_error& error) {
            std::cerr << "Race gate audio unavailable: " << error.what() << '\n';
        }
        audio.open_device();
        SDL_AudioSpec output;
        if (!SDL_GetAudioDeviceFormat(audio.device(), &output, nullptr))
            audio_error("Cannot read downhill playback format");
        sample_mix.freq = output.freq;
    }
    ~State() { audio.close_device(); }

    template<std::size_t N>
    void bind_ride_samples(SampleChannel* (&starts)[N], std::size_t pending = N) {
        if (!network_paused) bind_samples(audio.device(), starts, pending);
    }

    const Sample& sample(std::string_view file) {
        auto it = samples.find(file);
        if (it == samples.end()) it = samples.try_emplace(std::string(file), game.require(file)).first;
        return it->second;
    }

    const Sample* optional_sample(std::string_view file) {
        if (file.empty() || unavailable.contains(file)) return nullptr;
        try {
            return &sample(file);
        } catch (const std::runtime_error& error) {
            unavailable.emplace(file);
            std::cerr << "Rider sound unavailable: " << file << ": " << error.what() << '\n';
            return nullptr;
        }
    }

    bool play_at(StationaryVoice& source, glm::vec3 position, const Sample& clip, float volume, float rate) {
        // G 10106ab6..10106b0d: use the placement origin with zero velocity.
        source.position = position;
        source.bus.mix = listener ? listener->position(position, {}, true) : SourceMix{};
        // G US 1010689f / EU 101067ff: zero selects the clip's own rate.
        if (!source.voice.start(channels, sample_mix, source.bus, clip, volume, rate == 0 ? 1 : rate, false, effects_gain))
            return false;
        SampleChannel* starts[]{&source.voice.channel};
        bind_ride_samples(starts);
        return true;
    }

    bool rider_voice(const RideSoundEvent& event, float voices_gain, std::size_t slot, InitialMix initial) {
        if (event.file.empty()) return false;
        auto& rider = riders.at(slot);
        // G 100a38c0 releases the selected line before binding its replacement.
        rider.line.channel.stop();
        const auto* clip = optional_sample(event.file);
        if (!clip || !rider.line.start(channels, sample_mix, rider.speech, *clip, event.volume, event.rate, false, voices_gain,
                                       ReplacementOrder::stop_then_select, 0, initial))
            return false;
        SampleChannel* starts[]{&rider.line.channel};
        bind_ride_samples(starts);
        return true;
    }

    unsigned update(const RideAudioUpdate& event, std::size_t index) {
        auto& rider = riders.at(index);
        SampleChannel* starts[4];
        std::size_t count = 0;
        if (rider.board.failed || rider.speech.failed) throw std::runtime_error("Cannot queue rider sound");
        if (index == 0) {
            for (const auto& [id, hit] : collisions)
                if (hit.bus.failed) throw std::runtime_error("Cannot queue collision sound");
            for (const auto& [id, gate] : gates)
                if (gate.bus.failed) throw std::runtime_error("Cannot queue gate sound");
        }
        // G 100a1814/100a18d9 give the HUD rider priority 2000 on a new loop.
        // Other riders use 1000; updating a playing loop only changes its gain.
        const unsigned loop_priority = index == 0 ? 2000 : 1000;
        auto play = [&](RiderVoice& slot, const RideAudioVoice& voice, bool loop,
                        ReplacementOrder order = ReplacementOrder::stop_then_select) {
            if (const auto* clip = optional_sample(voice.file)) {
                if (slot.start(channels, sample_mix, rider.board, *clip, voice.base_volume, voice.base_rate,
                               loop, effects_gain, order, loop ? loop_priority : 0))
                    starts[count++] = &slot.channel;
            } else {
                slot.channel.stop();
            }
        };
        auto loop = [&](RiderVoice& slot, const RideAudioVoice& voice) {
            if (voice.file.empty()) {
                slot.channel.stop();
            } else if (voice.start) {
                play(slot, voice, true);
            } else if (slot.channel.stream) {
                slot.volume = voice.base_volume;
                slot.update_gain(effects_gain);
            }
        };
        loop(rider.riding, event.riding);
        loop(rider.canting, event.canting);
        const auto loops = count;
        if (event.impact.start) {
            if (event.edge == RideAudioEdge::crunch) {
                play(rider.crunch, event.impact, false);
            } else {
                // Both editions: takeoff and landing call 100a3e80 directly,
                // selecting a channel before replacing the old material handle.
                // Crunch and changed loops release their previous handle first.
                auto& slot = event.edge == RideAudioEdge::jump ? rider.jump : rider.landing;
                play(slot, event.impact, false, ReplacementOrder::select_then_stop);
            }
        }
        if (event.full_stop.start) play(rider.full_stop, event.full_stop, false);
        // Effects requested together start on the same device buffer.
        bind_ride_samples(starts, count);
        unsigned shots = 0;
        for (auto i = loops; i < count; ++i)
            if (starts[i]->stream) ++shots;
        return shots;
    }
};

DownhillSound::DownhillSound(const Installation& game, Milliseconds clock, float player_attenuation_floor, std::size_t riders)
    : state_(std::make_unique<State>(game, clock, player_attenuation_floor, riders)) {
    if (state_->wind) state_->wind->start(device(), state_->channels);
}
DownhillSound::~DownhillSound() = default;
void DownhillSound::set_effects_gain(float gain) { state_->effects_gain = gain; }
std::uint32_t DownhillSound::device() const { return state_->audio.device(); }
std::string_view DownhillSound::output_warning() const { return state_->audio.output_warning; }
unsigned DownhillSound::update(const RideAudioUpdate& update, std::size_t slot) { return state_->update(update, slot); }

 DownhillSound::MaterialPlayback DownhillSound::update_material(const RideAudioUpdate& event, const RideSoundEvent& line,
                                                                float voices_gain, std::size_t slot) {
     // G 100a1ace/100a1b8e request the line after the full-stop or takeoff effect,
     // before 100a1c8a spatializes that rider's direct cues in the same dispatch.
     const auto effects = update(event, slot);
     return {effects, state_->rider_voice(line, voices_gain, slot, InitialMix::current)};
 }

bool DownhillSound::material_voice(const RideSoundEvent& line, float voices_gain, std::size_t slot, glm::vec3 velocity) {
    if (state_->listener)
        state_->riders.at(slot).speech.mix = state_->listener->position(line.position, velocity, true);
    return state_->rider_voice(line, voices_gain, slot, InitialMix::current);
}

void DownhillSound::position_rider(std::size_t slot, glm::vec3 position, glm::vec3 velocity) {
    if (state_->listener)
        state_->riders.at(slot).position(*state_->listener, position, velocity, state_->player_floor, state_->effects_gain);
}

void DownhillSound::deactivate_rider(std::size_t slot) { state_->riders.at(slot).stop(); }

void DownhillSound::update_listener(const RideListener& view, bool dispatch) {
    auto& state = *state_;
    // G 100140bf..10014194: cross(forward, -Y), HTL inverse root,
    // then store each component of the right vector as a float.
    glm::vec3 right(view.forward.z, 0, -view.forward.x);
    const float squared = float(double(right.x) * right.x + double(right.z) * right.z);
    if (squared > 0) {
        const double inverse = ride_inverse_root(squared);
        right = {float(right.x * inverse), 0, float(right.z * inverse)};
    }
    state.listener.emplace(view.eye, right, view.chase ? view.velocity : glm::vec3(0));
    // G 100a1c7d, 100a41b4: both use the published rider velocity. Only
    // board effects get the player's attenuation floor.
    if (dispatch) position_rider(0, view.rider, view.velocity);
}

const glm::vec3& DownhillSound::listener_eye() const { return state_->listener->eye; }

void DownhillSound::finish_spatial_dispatch() {
    auto& state = *state_;
    const auto& listener = *state.listener;
    // G US 1010a0e7 / EU 1010a047: entry doesn't start a voice. A cue
    // can start between scans, so recover the previous membership from
    // the last query, even for placements that had no stream then.
    for (auto& [id, hit] : state.collisions) hit.observe(listener, state.last_dispatch_eye, true, state.effects_gain);
    for (auto& [id, gate] : state.gates) gate.observe(listener, state.last_dispatch_eye, false, state.effects_gain);
    state.last_dispatch_eye = listener.eye;
}

bool DownhillSound::collision(const RideSoundEvent& event) {
    auto& state = *state_;
    if (event.file.empty()) return false;
    const auto now = state.milliseconds();
    const auto hit = state.collisions.find(event.source);
    const auto last = hit == state.collisions.end() ? state.race_start : hit->second.started;
    // G 101068ab/10106a50: like a gate, a placed object has its own real-time timer.
    if (now - last < 2000) return false;
    const auto* clip = state.optional_sample(event.file);
    if (!clip) return false;
    // Keep only playing or cooling-down placements, never an array indexed
    // by the course's highest object ID. Don't evict a paused or draining tail.
    std::erase_if(state.collisions, [&](const auto& entry) {
        const auto& voice = entry.second.voice;
        return now - entry.second.started >= 2000 && entry.first != event.source && !voice.channel.playing();
    });
    auto& source = state.collisions[event.source];
    source.started = now;
    return state.play_at(source, event.position, *clip, event.volume, event.rate);
}

 bool DownhillSound::rider_voice(const RideSoundEvent& event, float voices_gain, std::size_t slot) {
     // G US 101094a7 / EU 10109407 starts at zero gain. Between observer
     // updates the clip advances silently, then G 100a1c8a applies the pose.
     const auto initial = state_->listener ? InitialMix::next_rider_dispatch : InitialMix::current;
     return state_->rider_voice(event, voices_gain, slot, initial);
 }

bool DownhillSound::gate(std::size_t index, glm::vec3 position) {
    auto& state = *state_;
    if (!state.beep) return false;
    // G 101068ab, 10106a8e: each physical gate has one real-time timer,
    // independent of the crossing rider and whether a channel is available.
    auto [entry, inserted] = state.gates.try_emplace(index);
    auto& gate = entry->second;
    if (inserted) gate.started = state.race_start;
    const auto now = state.milliseconds();
    if (now - gate.started < 2000) return false;
    gate.started = now;
    // G 10106b26 performs the initial spatial update. The gate callback
    // then disables attenuation, not pan or Doppler, for later updates.
    return state.play_at(gate, position, *state.beep, 1, 1);
}

unsigned DownhillSound::update_race(const LiveFrame& frame, std::span<const int> gate_ticks,
                                    std::span<const CourseGate> gates) {
    const auto& state = *state_;
    if (!state.beep || !frame.tick) return 0;
    if (state.listener && gates.size() != gate_ticks.size()) throw std::invalid_argument("Missing race gate positions");
    unsigned started = 0;
    for (std::size_t i = 0; i < gate_ticks.size(); ++i) {
        if (gate_ticks[i] != int(frame.tick - 1)) continue;
        started += gate(i, state.listener ? glm::vec3(gates[i].center) : glm::vec3(0));
    }
    return started;
}

bool DownhillSound::has_wind() const { return state_->wind.has_value(); }

WindGains DownhillSound::update_wind(glm::vec3 eye, double surface_height, bool camera_mode) {
    if (!has_wind()) return {};
    if (state_->network_paused) return state_->wind->gains;
    return state_->wind->update(eye, surface_height, camera_mode, state_->effects_gain);
}

void DownhillSound::update_output() {
    auto& state = *state_;
    if (!state.audio.needs_fallback()) return;
    std::vector<SDL_AudioStream*> streams;
    for (const auto* channel : state.channels)
        if (channel && (!state.network_paused || (state.wind && state.wind->owns(channel))))
            streams.push_back(channel->stream.get());
    state.audio.use_default(streams);
}

void DownhillSound::pause(bool paused) {
    if (!(paused ? SDL_PauseAudioDevice(device()) : SDL_ResumeAudioDevice(device())))
        audio_error("Cannot change rider playback state");
}

void DownhillSound::pause_network(bool paused) {
    auto& state = *state_;
    if (paused == state.network_paused) return;

    // The network pause holds the wind observer, not its sample clock.
    // Detach the other streams without draining or replacing them.
    std::vector<SDL_AudioStream*> streams;
    for (const auto* channel : state.channels)
        if (channel && (!state.wind || !state.wind->owns(channel))) streams.push_back(channel->stream.get());
    if (!streams.empty()) {
        const auto count = static_cast<int>(streams.size());
        if (paused) SDL_UnbindAudioStreams(streams.data(), count);
        else if (!SDL_BindAudioStreams(device(), streams.data(), count))
            audio_error("Cannot resume network rider playback");
    }
    state.network_paused = paused;
}

void DownhillSound::restart_round(std::size_t riders) {
    stop_rider();
    // Only after releasing the streams and pool links can slot addresses change.
    if (riders && riders != state_->riders.size()) state_->riders = std::vector<RiderChannels>(riders);
    state_->gates.clear();
    state_->collisions.clear();
    state_->race_start = state_->milliseconds();
}

void DownhillSound::reset() {
    restart_round();
    if (auto& wind = state_->wind) {
        wind->stop();
        wind->start(device(), state_->channels);
    }
}

void DownhillSound::stop_motion() {
    stop_board();
    if (state_->wind) state_->wind->stop();
}

void DownhillSound::stop_board() {
    auto& state = *state_;
    for (auto& rider : state.riders) rider.stop_board();
    for (auto& [id, hit] : state.collisions) hit.voice.channel.stop();
}

void DownhillSound::stop_rider() {
    auto& state = *state_;
    for (auto& rider : state.riders) rider.stop();
    for (auto& [id, hit] : state.collisions) hit.voice.channel.stop();
    if (state.last_dispatch_eye) {
        for (auto& [id, gate] : state.gates)
            if (gate.voice.channel.stream && placement_in_sound_range(*state.last_dispatch_eye, gate.position))
                gate.voice.channel.stop();
    }
    state.listener.reset();
    state.last_dispatch_eye.reset();
}
} // namespace boarder
