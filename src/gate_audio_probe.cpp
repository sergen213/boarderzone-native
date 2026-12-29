#include "gate_audio_probe.hpp"
#include "downhill_sound.hpp"
#include "live_ride.hpp"
#include "media_reader.hpp"
#include "sound.hpp"

#include <SDL3/SDL.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace boarder {
namespace {
thread_local std::uint64_t race_ms;

// SDL reads the driver at subsystem initialization, not device open. Never
// reuse an existing hardware subsystem or change the user's selected device.
struct DummyDriver {
    std::optional<std::string> previous;

    DummyDriver() {
        if (SDL_WasInit(SDL_INIT_AUDIO))
            throw std::runtime_error("Gate audio probe requires an uninitialized SDL audio subsystem");
        if (const auto* hint = SDL_GetHint(SDL_HINT_AUDIO_DRIVER)) previous = hint;
        if (previous != "dummy" && !SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE))
            audio_error("Cannot force SDL dummy gate playback");
    }

    ~DummyDriver() {
        if (previous == "dummy") return;
        SDL_ResetHint(SDL_HINT_AUDIO_DRIVER); // Restore environment or unset.
        const auto* hint = SDL_GetHint(SDL_HINT_AUDIO_DRIVER);
        if (previous && (!hint || *previous != hint) && !SDL_SetHint(SDL_HINT_AUDIO_DRIVER, previous->c_str()))
            SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, previous->c_str(), SDL_HINT_OVERRIDE);
    }
};

struct Postmix {
    std::vector<float> samples;
    std::atomic<std::size_t> used = 0;
    std::uint64_t deadline = 0;

    static void SDLCALL record(void* user, const SDL_AudioSpec*, float* data, int bytes) {
        auto& mix = *static_cast<Postmix*>(user);
        const auto offset = mix.used.load();
        const auto count = std::min(mix.samples.size() - offset, bytes / sizeof(float));
        std::copy_n(data, count, mix.samples.data() + offset);
        mix.used = offset + count;
    }

    void attach(DownhillSound& sound, std::size_t capacity) {
        samples.resize(capacity);
        if (!SDL_SetAudioPostmixCallback(sound.device(), record, this)) audio_error("Cannot monitor gate postmix");
        deadline = SDL_GetTicks() + 6000;
    }

    // Simulated time advances between captures. Only the mixer runs in real
    // time; dispatch and inspection both happen with the device paused.
    void check(DownhillSound& sound, std::span<const float> expected, std::size_t quiet, unsigned tick,
               std::array<float, 2> gain = {1, 1}) {
        const auto total = expected.size() + quiet;
        used = 0;
        sound.pause(false);
        while (used < total && SDL_GetTicks() < deadline) SDL_Delay(1);
        sound.pause(true);
        if (used < total) throw std::runtime_error("SDL dummy gate postmix timed out at tick " + std::to_string(tick));
        for (std::size_t i = 0; i < total; ++i) {
            const float target = i < expected.size() ? expected[i] * gain[i % 2] : 0;
            if (!(std::abs(samples[i] - target) <= 0.0001f))
                throw std::runtime_error("Gate postmix mismatch at tick " + std::to_string(tick) + ", stereo frame " +
                                         std::to_string(i / 2) + (i % 2 ? " right" : " left") + ": expected " +
                                         std::to_string(target) + ", heard " + std::to_string(samples[i]));
        }
    }
};
} // namespace

nlohmann::json check_gate_audio(const Installation& game, std::span<const GateCrossing> crossings) {
    if (crossings.empty() || crossings.back().tick >= 360000)
        throw std::runtime_error("Expected Village Easy crossings within one simulated hour");
    RaceTiming countdown(read_race_countdown(game), 2);
    const auto bytes = media::media_bytes(game.require("data/snd/beep.au"));
    auto au = read_au(bytes);
    if (au.channels != 1 || au.rate != 22050 || au.encoded.size() != 10614)
        throw std::runtime_error("Expected the original mono 22050 Hz, 10614-frame data/snd/beep.au");
    auto storage = std::make_unique_for_overwrite<std::int16_t[]>(au.encoded.size());
    const auto pcm = au.decode({storage.get(), au.encoded.size()});
    if (std::ranges::none_of(pcm, [](int sample) { return std::abs(sample) > 327; }))
        throw std::runtime_error("No audible signal in data/snd/beep.au");

    DummyDriver dummy;
    AudioSubsystem audio;
    const auto* driver = SDL_GetCurrentAudioDriver();
    if (!driver || std::string_view(driver) != "dummy")
        throw std::runtime_error("Refusing to open non-dummy gate playback");
    Postmix mix; // Callback data outlives the device, including on exceptions.
    race_ms = 0;
    DownhillSound sound(game, [] { return race_ms; });
    sound.pause(true);
    SDL_AudioSpec device;
    if (!SDL_GetAudioDeviceFormat(sound.device(), &device, nullptr)) audio_error("Cannot query gate playback format");
    if (device.channels != 2 || device.freq < 22050 || device.freq > 192000)
        throw std::runtime_error("Gate probe requires a stereo dummy mixer at 22050–192000 Hz");

    // Convert the decoded file independently at unity gain and its authored
    // rate. Compare the entire waveform, including the resampled tail.
    const SDL_AudioSpec source{SDL_AUDIO_S16, 1, static_cast<int>(au.rate)};
    const SDL_AudioSpec output{SDL_AUDIO_F32, 2, device.freq};
    Uint8* converted = nullptr;
    int length = 0;
    if (!SDL_ConvertAudioSamples(&source, reinterpret_cast<const Uint8*>(pcm.data()), static_cast<int>(pcm.size_bytes()),
                                 &output, &converted, &length))
        audio_error("Cannot resample reference gate beep");
    const std::unique_ptr<Uint8, decltype(&SDL_free)> buffer(converted, SDL_free);
    const std::span<const float> reference(reinterpret_cast<const float*>(converted), length / sizeof(float));
    if (reference.size() < 2 || reference.size() % 2)
        throw std::runtime_error("SDL did not produce complete stereo frames for the gate beep");
    const auto quiet = 2 * std::size_t(device.freq / 20); // 50 ms per silent window.
    mix.attach(sound, reference.size() + quiet);

    LiveFrame frame;
    std::array<int, 5> gates{-1, -1, -1, -1, -1};
    std::array<unsigned, 5> eligible{};
    eligible.fill(200); // The initial cooldown starts on race initialization.
    std::array<unsigned, 4> starts{};
    std::size_t voices = 0;
    auto requested = nlohmann::json::array();
    const unsigned last_tick = crossings.back().tick;
    for (unsigned tick = 0; tick <= last_tick; ++tick) {
        race_ms = tick * 10;
        frame.tick = tick + 1;
        countdown.step();
        frame.ready = countdown.ready_visible();
        frame.go = countdown.go_visible();
        frame.released = countdown.player_released();
        bool due = false;
        while (!crossings.empty() && crossings.front().tick <= tick) {
            const auto [step, gate] = crossings.front();
            if (step != tick || gate >= gates.size() || gates[gate] == int(tick) || !frame.released)
                throw std::runtime_error("Invalid Village Easy gate crossing at tick " + std::to_string(step));
            requested.push_back({{"tick", step}, {"gate", gate}});
            gates[gate] = int(tick);
            if (tick >= eligible[gate]) {
                if (due || voices == starts.size()) throw std::runtime_error("Expected four separated Village Easy beeps");
                eligible[gate] = tick + 200; // Two seconds per authored object.
                due = true;
            }
            crossings = crossings.subspan(1);
        }
        if (due) {
            mix.check(sound, {}, quiet, tick);
            frame.phase = voices == 3 ? RacePhase::finished : RacePhase::running;
        }
        // This probe compares the unpositioned mix against the decoded AU.
        const auto started = sound.update_race(frame, gates, {});
        if (started != unsigned(due))
            throw std::runtime_error("Unexpected gate voice count at tick " + std::to_string(tick) + ": " +
                                     std::to_string(started));
        if (started) {
            starts[voices++] = tick;
            if (frame.terminal()) sound.stop_motion();
            mix.check(sound, reference, quiet, tick);
        }
    }
    if (!crossings.empty()) throw std::runtime_error("Village Easy gate crossings are not in tick order");
    if (voices != starts.size()) throw std::runtime_error("Village Easy did not play all four timed gate beeps");
    if (last_tick > starts.back()) mix.check(sound, {}, quiet, last_tick);
    // Independent listening checks, not additional crossings of the solo
    // rider. At six units the first update uses floor(64 / 2.8) gain steps.
    // The next spatial dispatch drops distance loss but still follows pan.
    constexpr std::array<float, 2> initial{0, 22.f / 64}, turned{1, 0};
    sound.update_listener({{}, {0, 0, 1}, {}}, true);
    race_ms += 2000;
    if (!sound.gate(0, {6, 0, 0})) throw std::runtime_error("Cannot play the positioned gate");
    mix.check(sound, reference, quiet, race_ms / 10, initial);
    race_ms += 2000;
    if (!sound.gate(0, {6, 0, 0})) throw std::runtime_error("Cannot replay the positioned gate");
    sound.update_listener({{}, {0, 0, -1}, {}}, true);
    sound.finish_spatial_dispatch();
    mix.check(sound, reference, quiet, race_ms / 10, turned);
    const auto suppressed = requested.size() - voices;
    return {{"status", "PASS"}, {"driver", driver}, {"crossings", std::move(requested)}, {"start_ticks", starts},
            {"suppressed_crossings", suppressed}, {"source_hz", au.rate}, {"source_frames", pcm.size()},
            {"postmix_hz", device.freq}, {"channels", device.channels},
            {"stereo_frames_per_beep", reference.size() / 2}, {"unity_pcm_matches", voices},
            {"silent_frames_per_window", quiet / 2}, {"finish_survived_stop_motion", true},
            {"spatial", {{"initial_stereo_gain", initial}, {"turned_stereo_gain", turned},
                         {"stereo_frames_compared", reference.size()}}}};
}
} // namespace boarder
