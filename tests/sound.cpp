#include "music.hpp"
#include "music_session.hpp"
#include "ride_music.hpp"
#include "sound.hpp"
#include "wave_track.hpp"

#include <QCoreApplication>
#include <QSettings>
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <random>
#include <span>
#include <sstream>
#include <stdexcept>

namespace {
constexpr float faded_menu_level = .5f * (12.f / 64);

struct PostmixProbe;
thread_local PostmixProbe* postmix_probe = nullptr;

struct PostmixProbe {
    SDL_AudioPostmixCallback record;
    void* target;
    SDL_AudioStream* stream = nullptr;

    PostmixProbe(SDL_AudioPostmixCallback callback, void* data) : record(callback), target(data) { postmix_probe = this; }
    ~PostmixProbe() { postmix_probe = nullptr; }
};

struct MenuPcm {
    std::atomic<double> seconds{0};
    double first_audible = -1;
    bool heard_body = false;
    bool looped = false;

    static void SDLCALL record(void* target, const SDL_AudioSpec* spec, float* buffer, int bytes) {
        auto& pcm = *static_cast<MenuPcm*>(target);
        // Postmix runs at the output device's rate, not the ADP source rate.
        const auto count = static_cast<std::size_t>(bytes) / sizeof(float);
        const double start = pcm.seconds.load(std::memory_order_relaxed);
        const double duration = double(count) / (spec->channels * spec->freq);
        if (pcm.first_audible < 0 && std::ranges::any_of(std::span(buffer, count), [](float value) { return value != 0; }))
            pcm.first_audible = start;
        // Inspect whole buffers away from resampled transitions. The tolerance
        // is much less than one mixer gain step, even at half amplitude.
        const auto plateau = [&](float level) {
            return std::ranges::all_of(std::span(buffer, count), [level](float v) { return std::abs(v - level) < .001f; });
        };
        if (start > 2.3 && start < 2.8 && plateau(faded_menu_level)) pcm.heard_body = true;
        if (start > 3 && start < 3.45 && plateau(-faded_menu_level)) pcm.looped = true;
        pcm.seconds.store(start + duration, std::memory_order_release);
    }
};
} // namespace

extern "C" bool SDLCALL __real_SDL_BindAudioStream(SDL_AudioDeviceID device, SDL_AudioStream* stream);

// Observe the real logical device while it is still paused.
extern "C" bool SDLCALL __wrap_SDL_BindAudioStream(SDL_AudioDeviceID device, SDL_AudioStream* stream) {
    if (!__real_SDL_BindAudioStream(device, stream)) return false;
    if (!postmix_probe) return true;
    postmix_probe->stream = stream;
    return !postmix_probe->record || SDL_SetAudioPostmixCallback(device, postmix_probe->record, postmix_probe->target);
}

namespace {
using namespace boarder;
using namespace std::string_literals;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class Action>
void reject(Action action, std::string_view reason) {
    try {
        action();
    } catch (const std::runtime_error& error) {
        if (std::string_view(error.what()).contains(reason)) return;
        throw;
    }
    throw std::runtime_error("Accepted invalid audio: " + std::string(reason));
}

void pcm() {
    // AU's fields are big endian. The first mono example has an exact 24-byte
    // header and a rate different from the original game's usual 22050 Hz.
    auto mono = ".snd\0\0\0\x18\0\0\0\x08\0\0\0\x01\0\0\x2b\x11\0\0\0\x01"
                "\xff\x7f\xfe\x7e\xd5\x55\x90\x10"s;
    auto sound = read_au(mono);
    check(sound.rate == 11025 && sound.channels == 1, "AU header byte order");
    std::array<std::int16_t, 8> data;
    const auto decoded = sound.decode(data);
    check(std::ranges::equal(decoded, std::array{0, 0, 8, -8, 716, -716, 15996, -15996}),
          "G.711 sign, bias or exponent");
    check(sound.decode(data).empty(), "AU restarted at EOF");

    const auto header = ".snd\0\0\0\x1d\0\0\0\x03\0\0\0\x01\0\0\x56\x22\0\0\0"s;
    const auto stereo = header + "\x02none\0\x80\x00\x7e\xfe"s;
    auto odd = read_au(stereo);
    check(std::ranges::equal(odd.decode(data), std::array{32124, -32124}) && odd.decode(data).empty(),
          "Stereo playback included a pair completed by the exporter trailer");
    auto partial = stereo.substr(0, stereo.size() - 2);
    partial[11] = 1;
    reject([&] { read_au(partial); }, "no complete AU playback frame");

    auto even = stereo;
    even[11] = 4;
    auto pairs = read_au(even);
    check(pairs.channels == 2 && pairs.rate == 22050, "stereo header");
    check(pairs.decode(std::span(data).first(1)).empty(), "consumed half a frame");
    check(std::ranges::equal(pairs.decode(std::span(data).first(3)), std::array{32124, -32124}),
          "wrong interleave or odd output length");
    check(std::ranges::equal(pairs.decode(data), std::array{-8, 8}) && pairs.decode(data).empty(),
          "Stereo playback did not end after the last declared pair");

    const auto padded = header + "\x01none\0\xff\x80\x00\x7e"s;
    auto single = read_au(padded);
    check(std::ranges::equal(single.decode(data), std::array{0, 32124, -32124}) && single.decode(data).empty(),
          "Mono playback did not end after the last declared sample");
    reject([&] { read_au(stereo + "x"); }, "trailing data");
    mono[23] = 3;
    reject([&] { read_au(mono); }, "invalid AU header");
    mono[23] = 1;
    mono[4] = '\x7f';
    reject([&] { read_au(mono); }, "truncated");
}

struct Fixture {
    fs::path root = fs::temp_directory_path() / ("boarderzone-sounds-" + std::to_string(std::random_device{}()));
    Fixture() { check(fs::create_directory(root), "Cannot create sound fixture"); }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }
    void write(const fs::path& file, const std::string& bytes) const {
        const auto path = root / file;
        fs::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary);
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
};

const auto song = "\x17\x42\x00\x04\x62\x06\x9c\xff\x00\x64\x00\x00\x79\x4b"s;
const auto mono_song = "\x17\x42\x00\x04\x60\x03\x00\x00\x00\x79"s;

void menu_music_availability(const Fixture& fixture) {
    constexpr auto config = "Data/Sound/Config.txt";
    constexpr auto track = "data/music/menu.adp";
    check(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "no-such-audio-driver", SDL_HINT_OVERRIDE),
          "Cannot suppress test audio output");

    const Installation missing(fixture.root);
    MenuMusic missing_music(missing);
    reject([&] { missing_music.set_master(0); }, "Missing game file: data/music/menu.adp");

    fixture.write(config, "enable_sound_system = 0;");
    const Installation disabled(fixture.root);
    MenuMusic disabled_music(disabled);
    disabled_music.set_master(1);
    check(!disabled_music, "Explicitly disabled menu music tried to start");

    fixture.write(config, "enable_sound_system = 1; enable_music = 0;");
    fixture.write(track, song);
    const Installation no_device(fixture.root);
    MenuMusic unavailable(no_device);
    reject([&] { unavailable.set_master(0); }, "Cannot initialize SDL audio");
}

std::string stereo_block(unsigned char predictor_high, std::size_t frames = 1012) {
    std::string bytes = "\x17\x42\x00\x00\x00\x06\x00\x00\x00\x00\x00\x00"s;
    const auto length = bytes.size() + frames;
    bytes[2] = static_cast<char>(length & 0xff);
    bytes[3] = static_cast<char>(length >> 8);
    bytes[7] = bytes[10] = static_cast<char>(predictor_high);
    unsigned char checksum = 0;
    for (unsigned char byte : bytes) checksum += byte;
    bytes[4] = static_cast<char>(checksum);
    bytes.resize(length, '\0');
    return bytes;
}

void menu_music_muted_start(const Fixture& fixture) {
    constexpr auto track = "data/music/menu.adp";
    // 64 blocks of 1012 stereo frames, about 2.94 seconds. The first 12
    // have a negative predictor, the rest positive; code 0 at step 0
    // keeps the predictor constant. The loop boundary is audible in PCM.
    const auto intro = stereo_block(0xc0), body = stereo_block(0x40);
    std::string bytes;
    bytes.reserve(64 * intro.size());
    for (int i = 0; i < 64; ++i) bytes += i < 12 ? intro : body;
    fixture.write(track, bytes);

    check(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512", SDL_HINT_OVERRIDE),
          "Cannot set the menu PCM buffer size");

    const Installation game(fixture.root);
    MenuPcm pcm, restarted;
    MenuMusic music(game);
    {
        const PostmixProbe observe(MenuPcm::record, &pcm);
        music.set_master(0);
    }
    check(bool(music), "Menu music did not start while muted");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
    const auto pump_until = [&](double seconds) {
        while (pcm.seconds.load(std::memory_order_acquire) < seconds) {
            check(std::chrono::steady_clock::now() < deadline, "Menu music stopped producing output");
            music.update();
            SDL_Delay(5);
        }
    };
    pump_until(2.25);
    const auto muted_seconds = pcm.seconds.load(std::memory_order_acquire);
    music.set_master(1);
    pump_until(3.5);
    music.stop(); // Closes the device before reading the callback's observations.

    check(pcm.first_audible >= 0, "Menu music stayed silent after unmuting");
    check(pcm.first_audible >= muted_seconds, "Muted menu music leaked samples");
    // Unmuting reveals the positive body at the fully faded gain (12/64).
    // Returning to the negative intro afterwards proves the stream looped.
    check(pcm.heard_body, "Unmuting restarted the menu song or its fade");
    check(pcm.looped, "Menu music did not loop at its end");

    // Entering the menu after stopping for a ride starts a fresh, silent
    // fade immediately, without waiting for the first menu timer update.
    {
        const PostmixProbe observe(MenuPcm::record, &restarted);
        music.set_master(1);
    }
    const auto restart_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (restarted.seconds.load(std::memory_order_acquire) < .025) {
        check(std::chrono::steady_clock::now() < restart_deadline, "Returning to the menu did not start playback");
        SDL_Delay(5);
    }
    music.stop();
    check(restarted.first_audible < 0, "Returning to the menu reused the completed fade");
}

void menu_sample_mix() {
    // Pull stereo frames synchronously from SDL without opening a device,
    // changing rate, or counting callbacks.
    const SDL_AudioSpec source{SDL_AUDIO_S16, 2, 22050};
    const SDL_AudioSpec output{SDL_AUDIO_F32, 2, 22050};
    const std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> stream(
        SDL_CreateAudioStream(&source, &output), SDL_DestroyAudioStream);
    check(bool(stream), "Cannot create menu cue test stream");

    constexpr std::array<std::int16_t, 4> pcm{16384, -8192, -16384, 8192};
    const auto mix = [&](float clip_gain, float master_gain) {
        const MenuSoundSample sample{nullptr, clip_gain};
        std::array<float, pcm.size()> frames;
        check(SDL_SetAudioStreamGain(stream.get(), sample.playback_gain(master_gain)) &&
              SDL_PutAudioStreamData(stream.get(), pcm.data(), sizeof(pcm)) &&
              SDL_GetAudioStreamData(stream.get(), frames.data(), sizeof(frames)) == int(sizeof(frames)),
              "Cannot mix menu cue frames");
        return frames;
    };

    constexpr float master = 0x1.000002p-5f;
    constexpr std::array first_step{1.f / 128, -1.f / 256, -1.f / 128, 1.f / 256};
    // The first product is (1 - 2^-46)/64: storing it in a float before
    // truncation would round it to 1/64 and let the quiet cue leak.
    check(mix(0x1.fffffcp-2f, master) == std::array<float, 4>{} &&
          mix(0.5f, master) == first_step,
          "Menu cue crossed the first audible step at the wrong gain");
    check(mix(0.75f, 3.f / 128) == first_step,
          "Menu cue did not quantize the product of clip and master gains");
}

void menu_sounds(const Fixture& fixture) {
    constexpr auto config = "data/main_menu/sounds/sound_config.txt";
    const auto sample = ".snd\0\0\0\x18\0\0\0\x01\0\0\0\x01\0\0\x2b\x11\0\0\0\x01\xfe"s;
    fixture.write("cue.au", sample);
    fixture.write("<no>", sample);
    for (int i = 0; i < 6; ++i) fixture.write("cue" + std::to_string(i) + ".au", sample);
    fixture.write(config, R"(focused_sound = "cue.au"; pressed_sound = "<NO>"; key_pressed_sound = "<no>";)");
    const Installation game(fixture.root);
    const auto entries = sound_catalog(game);
    const auto cue = std::ranges::find(entries, std::string_view{"cue.au"}, &SoundEntry::key);
    check(cue != entries.end() && cue->volume == 1, "Omitted action gain did not default to one");

    auto templates = R"(
        First { sound = "cue.au"; sound_volume = 0.25; };
        Repeat { sound = "cue.au"; sound_volume = 0.75; };
        Silent { sound = ""; };
        CaseAlias { sound = "CUE.AU"; sound_volume = 0.5; };
    )"s;
    for (int i = 0; i < 6; ++i)
        templates += "Page" + std::to_string(i) + " { sound = \"cue" + std::to_string(i) + ".au\"; };\n";
    const auto load_pages = [&](std::string_view data) {
        return MenuPageSounds(game, parse_settings("page_list.txt", data));
    };
    const auto pages = load_pages(templates);
    const auto first = pages.sample("first");
    const auto repeat = pages.sample("repeat");
    const auto alias = pages.sample("casealias");
    check(first.file && first.file == repeat.file && first.file == alias.file &&
          first.gain == 0.25f && repeat.gain == 0.25f && alias.gain == 0.5f,
          "Page cue lost first gain or case-exact cache identity");
    reject([&] { load_pages(templates + R"(Overflow { sound = ""; };)"); }, "maximum 8");
    reject([&] { load_pages(templates + R"(Overflow { sound = "cue.au"; };)"); }, "maximum 8");

    MenuSoundPlayer player(game);
    check(player.play(MenuSoundAction::focus, 1) && player.play(MenuSoundAction::focus, 1) &&
          !player.play(MenuSoundAction::press, 1) && player.play(MenuSoundAction::type, 1) &&
          player.play_page(first, 1) && !player.play_page(pages.sample("silent"), 1) &&
          player.update() == 3, "Action or page cue replaced another slot, or silence stopped playback");
    player.stop();

    fixture.write(config, R"(focused_volume = 0.25; pressed_sound = "cue.au";)");
    MenuSoundPlayer defaults(game);
    check(defaults.play(MenuSoundAction::press, 1) && !defaults.play(MenuSoundAction::focus, 1) &&
          !defaults.play(MenuSoundAction::type, 1) && defaults.update() == 1,
          "Missing action names did not remain disabled or interrupted the press");
    defaults.stop();

    fixture.write(config, R"(focused_sound = "cue.au"; pressed_sound = "cue.au"; key_pressed_sound = "cue.au";)");
    MenuSoundPlayer all_actions(game);
    check(all_actions.play(MenuSoundAction::focus, 1) && all_actions.play(MenuSoundAction::press, 1) &&
          all_actions.play(MenuSoundAction::type, 1) && all_actions.update() == 3,
          "Fixed action slots shared a voice when configured with the same sample");
    all_actions.stop();

    fixture.write(config, R"(focused_sound = "";)");
    reject([&] { MenuSoundPlayer invalid(game); }, "Invalid game path");
}

std::string pcm_wave(int channels, int bits, int rate, std::string_view samples, bool pad = true) {
    const auto alignment = channels * (bits / 8);
    std::string chunks = "WAVEfmt ";
    const auto little = [](std::string& output, std::uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) output.push_back(static_cast<char>((value >> (8 * i)) & 0xff));
    };
    little(chunks, 16, 4); // fmt size
    little(chunks, 1, 2);  // PCM
    little(chunks, channels, 2);
    little(chunks, rate, 4);
    little(chunks, rate * alignment, 4);
    little(chunks, alignment, 2);
    little(chunks, bits, 2);
    chunks += "data";
    little(chunks, static_cast<std::uint32_t>(samples.size()), 4);
    chunks += samples;
    if (pad && samples.size() % 2) chunks += '\x55'; // Distinguish padding from silence.
    std::string wave = "RIFF";
    little(wave, static_cast<std::uint32_t>(chunks.size()), 4);
    return wave + chunks;
}

void wave_streams(const Fixture& fixture) {
    constexpr std::array codes{0x00, 0x80, 0xff, 0x7f, 0x81, 0x01, 0xfe};
    constexpr std::array levels{-32768, 0, 32512, -256, 256, -32512, 32256};
    for (const int channels : {1, 2}) {
        const auto file = channels == 1 ? "mono.wav" : "stereo.wav";
        const int rate = channels == 1 ? 8000 : 96000;
        // Cross the decoder's refill boundary with different neighbors and an uneven tail.
        std::string data(8200 + channels, '\0');
        for (std::size_t i = 0; i < data.size(); ++i)
            data[i] = static_cast<char>(codes[i % codes.size()]);
        fixture.write(file, pcm_wave(channels, 8, rate, data));
        detail::WaveTrack stream(fixture.root / file);
        check(stream.channels == channels && stream.rate == rate, "8-bit WAV lost its source layout");
        std::size_t offset = 0;
        for (auto samples = stream.next(); !samples.empty(); samples = stream.next()) {
            check(samples.size() % channels == 0 && samples.size() <= data.size() - offset,
                  "WAV refill split a stereo pair or read the RIFF pad");
            for (const auto sample : samples) {
                check(sample == levels[offset % levels.size()], "Unsigned WAV conversion or channel order");
                ++offset;
            }
        }
        check(offset == data.size(), "WAV stopped before consuming all frames");
        stream.rewind();
        const auto rewound = stream.next();
        check(rewound.size() >= levels.size() && std::ranges::equal(rewound.first(levels.size()), levels),
              "WAV rewind did not restore the first samples");

        const MusicDirectory folder(fixture.root);
        SoundPlayback playback(folder.require(file), SoundGroup::music);
        check(playback.channels() == channels && playback.rate() == rate, "8-bit custom music lost its source layout");
    }

    fixture.write("unpadded.wav", pcm_wave(1, 8, 22050, "\x00\x80\xff"s, false));
    detail::WaveTrack unpadded(fixture.root / "unpadded.wav");
    check(std::ranges::equal(unpadded.next(), std::array{-32768, 0, 32512}) && unpadded.next().empty(),
          "Odd final mono WAV without a pad lost a sample or overread");
    fixture.write("incomplete.wav", pcm_wave(2, 8, 22050, "\xff\x00\x80"s));
    reject([&] { detail::WaveTrack partial(fixture.root / "incomplete.wav"); }, "Invalid WAV sample data");

    auto malformed = pcm_wave(2, 8, 22050, "\xff\x00"s);
    malformed[28] = '\0'; // Wrong byte rate.
    fixture.write("byte-rate.wav", malformed);
    reject([&] { detail::WaveTrack wrong_rate(fixture.root / "byte-rate.wav"); }, "Expected mono or stereo");
    malformed = pcm_wave(2, 8, 22050, "\xff\x00"s);
    malformed[32] = '\x01'; // Mono alignment in a stereo file.
    fixture.write("stride.wav", malformed);
    reject([&] { detail::WaveTrack wrong_stride(fixture.root / "stride.wav"); }, "Expected mono or stereo");
    fixture.write("24-bit.wav", pcm_wave(1, 24, 22050, "\x00\x00\x00"s));
    reject([&] { detail::WaveTrack unsupported(fixture.root / "24-bit.wav"); }, "Expected mono or stereo");

    fixture.write("signed.wav", pcm_wave(1, 16, 11025, "\x00\x80\x34\x12\xff\x7f"s));
    detail::WaveTrack signed_pcm(fixture.root / "signed.wav");
    check(signed_pcm.channels == 1 && signed_pcm.rate == 11025 &&
          std::ranges::equal(signed_pcm.next(), std::array{-32768, 0x1234, 32767}) && signed_pcm.next().empty(),
          "16-bit mono WAV no longer yields the original signed PCM");
}

void custom_music(const Fixture& fixture) {
    // One stereo frame at 48 kHz, with an odd, padded metadata chunk.
    const auto wave = "RIFF\x32\0\0\0WAVE"
                      "fmt \x10\0\0\0\x01\0\x02\0\x80\xbb\0\0\0\xee\x02\0\x04\0\x10\0"
                      "JUNK\x01\0\0\0x\0"
                      "data\x04\0\0\0\xff\x7f\0\x80"s;
    const auto root = fixture.root;
    reject([&] { MusicDirectory missing(root / "absent"); }, "existing music folder");
    reject([&] { MusicDirectory relative("."); }, "existing music folder");
    reject([&] { MusicDirectory empty(root); }, "No playable");
    fixture.write("nested/outside.adp", song);
    fixture.write("cover.png", wave);
    fs::create_symlink(root / "nested/outside.adp", root / "link.adp");
    fs::create_directory_symlink(root / "nested", root / "alias");
    reject([&] { MusicDirectory alias(root / "alias"); }, "existing music folder");
    reject([&] { MusicDirectory file(root / "cover.png"); }, "existing music folder");
    reject([&] { MusicDirectory no_direct_songs(root); }, "No playable");

    fixture.write("broken.adp", std::string(song.size(), 'x'));
    fixture.write("empty.wav", "");
    fixture.write("short.wav", wave.substr(0, wave.size() - 1));
    auto bad = wave;
    bad[20] = 3; // Not integer PCM.
    fixture.write("float.wav", bad);
    bad = wave;
    bad[32] = 2;
    fixture.write("alignment.wav", bad);
    bad = wave;
    bad[50] = '\xff'; // Payload extends beyond RIFF.
    fixture.write("length.wav", bad);
    bad = wave;
    bad[50] = 3; // A trailing padding byte is not part of a stereo frame.
    fixture.write("partial.wav", bad);
    fixture.write("huge.wav", wave);
    fs::resize_file(root / "huge.wav", 128 * 1024 * 1024 + 1);
    reject([&] { MusicDirectory invalid(root); }, "No playable");
    reject([&] { SoundPlayback oversized(root / "huge.wav", SoundGroup::music); }, "oversized WAV");
    reject([&] { SoundPlayback truncated(root / "length.wav", SoundGroup::music); }, "Truncated WAV chunk");

    fixture.write("z.adP", song);
    fixture.write("A.WaV", wave);
    fixture.write("a.WaV", wave);
    detail::WaveTrack decoded(root / "A.WaV");
    check(std::ranges::equal(decoded.next(), std::array{32767, -32768}) && decoded.next().empty(),
          "16-bit stereo WAV no longer preserves interleaved PCM");
    const MusicDirectory folder(root);
    const auto songs = folder.playlist();
    check(songs.size() == 3 && songs[0].key == "A.WaV" && songs[1].key == "a.WaV" &&
          songs[2].key == "z.adP" && folder.skipped() == 9, "Custom song order, filtering or spelling");
    check(std::ranges::all_of(songs, [](const SoundEntry& entry) {
        return entry.group == SoundGroup::music && entry.tracks && entry.halfpipe && entry.volume == .3f;
    }), "Custom playlist bypasses music mix or excludes a ride type");
    reject([&] { folder.require("../outside.adp"); }, "missing");
    reject([&] { folder.require("nested/outside.adp"); }, "missing");
    reject([&] { folder.require("link.adp"); }, "missing");
    reject([&] { folder.require((root / "z.adP").native()); }, "missing");
    const auto outputs = audio_outputs();
    check(!outputs.empty() && !outputs.front().empty(), "No named dummy playback output");
    set_audio_output(outputs.front());
    {
        const PostmixProbe observe(nullptr, nullptr);
        SoundPlayback pcm(folder.require(songs[0].key), songs[0].group);
        check(pcm.output_warning().empty(), "Named dummy output fell back to the default");
        check(pcm.rate() == 48000 && pcm.channels() == 2 && pcm.update(.3f, true),
              "Custom WAV ignored source format or failed to loop");
        pcm.pause(true);
        const auto before = SDL_GetAudioStreamDevice(observe.stream);
        const auto queued = SDL_GetAudioStreamQueued(observe.stream);
        SDL_Event removed{};
        removed.type = SDL_EVENT_AUDIO_DEVICE_REMOVED;
        removed.adevice.which = before;
        check(SDL_PushEvent(&removed), "Cannot signal output removal");
        pcm.pause(true);
        const auto after = SDL_GetAudioStreamDevice(observe.stream);
        check(after && after != before && SDL_AudioDevicePaused(after) && queued > 0 &&
                  SDL_GetAudioStreamQueued(observe.stream) == queued && audio_output() == outputs.front() &&
                  pcm.output_warning().contains("system default"),
              "Device removal lost the paused music queue or replaced the preferred output");
        pcm.pause(false);
        check(!SDL_AudioDevicePaused(after) && pcm.update(.3f, true), "Music did not resume on the replacement");
    }
    {
        const auto missing = outputs.front() + " (disconnected)";
        set_audio_output(missing);
        SoundPlayback adp(folder.require(songs[2].key), songs[2].group);
        check(adp.rate() == 44100 && adp.channels() == 2, "Custom ADP lost default rate");
        check(adp.output_warning().contains(missing) && adp.output_warning().contains("system default") &&
              adp.update(.3f, false) && audio_output() == missing,
              "Missing device lost the preference, skipped the warning or blocked music playback");
    }
    {
        set_audio_output({});
        SoundPlayback pcm(folder.require(songs[0].key), songs[0].group);
        check(pcm.output_warning().empty() && pcm.update(.3f, false), "Cannot return to system playback");
    }
    fs::remove(root / "z.adP");
    fs::create_symlink(root / "nested/outside.adp", root / "z.adP");
    reject([&] { folder.require(songs[2].key); }, "replaced");
}

struct LoopPcm {
    std::atomic<unsigned> buffers{0};
    unsigned wav = 0, adp = 0, gaps = 0;
    bool audible = false;

    static void SDLCALL record(void* target, const SDL_AudioSpec* spec, float* buffer, int bytes) {
        auto& pcm = *static_cast<LoopPcm*>(target);
        const auto samples = std::span(buffer, static_cast<std::size_t>(bytes) / sizeof(float));
        pcm.audible |= std::ranges::any_of(samples, [](float value) { return std::abs(value) > .005f; });
        const auto plateau = [&](float left) {
            if (spec->channels != 2 || samples.empty()) return false;
            for (std::size_t i = 0; i < samples.size(); i += 2)
                if (std::abs(samples[i] - left) >= .001f || std::abs(samples[i + 1] + left) >= .001f) return false;
            return true;
        };
        // Ignore the first buffer's resampler startup. All subsequent
        // output must remain at the selected song's level in both channels.
        if (pcm.buffers.load(std::memory_order_relaxed)) {
            constexpr float gain = 14.f / 64; // 0.3 * 0.75, quantized.
            if (plateau(.5f * gain)) ++pcm.wav;
            else if (plateau(-.25f * gain)) ++pcm.adp;
            else ++pcm.gaps;
        }
        pcm.buffers.fetch_add(1, std::memory_order_release);
    }
};

void short_music_loops(const Fixture& fixture) {
    constexpr auto wav = "tiny.wav";
    constexpr auto adp = "tiny.adp";
    const auto frame = "\x00\x40\x00\xc0"s;
    fixture.write(wav, pcm_wave(2, 16, 44100, frame + frame + frame));
    // One stereo frame with code zero leaves both predictors unchanged.
    fixture.write(adp, "\x17\x42\x00\x04\x63\x06\x00\xe0\x00\x00\x20\x00\x00"s);
    QSettings settings("boarderzone-native", "viewer");
    settings.setValue(ride_music_directory_key, QString::fromStdString(fixture.root.string()));
    const Installation game(fixture.root);
    RideMusicCounters counters;
    LoopPcm first, next, previous;
    std::optional<RideMusic> ride;
    {
        const PostmixProbe observe(LoopPcm::record, &first);
        ride.emplace(game, false, .75f, counters);
    }
    settings.remove(ride_music_directory_key);
    const auto first_song = ride->song();
    check(first_song == wav || first_song == adp, "Short custom ride music did not start");
    const auto pump = [&](const LoopPcm& pcm) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (pcm.buffers.load(std::memory_order_acquire) < 7) {
            check(std::chrono::steady_clock::now() < deadline, "Short ride music stopped feeding its output");
            SDL_Delay(35);
            ride->update();
        }
    };
    // A paused ride still feeds its stream, without advancing the playlist.
    pump(first);
    check(ride->song() == first_song, "A short loop advanced the playlist while pumping music");
    {
        const PostmixProbe observe(LoopPcm::record, &next);
        ride->change(1);
    }
    const auto next_song = ride->song();
    check((next_song == wav || next_song == adp) && next_song != first_song, "Next did not switch short songs");
    pump(next);
    {
        const PostmixProbe observe(LoopPcm::record, &previous);
        ride->change(-1);
    }
    check(ride->song() == first_song, "Previous did not restore the first short song");
    pump(previous);
    const bool wav_first = first_song == wav;
    ride.reset();

    const auto steady = [](const LoopPcm& pcm, bool is_wav) {
        return pcm.gaps == 0 && (is_wav ? pcm.wav >= 6 && pcm.adp == 0 : pcm.adp >= 6 && pcm.wav == 0);
    };
    check(steady(first, wav_first) && steady(next, !wav_first) && steady(previous, wav_first),
          "Short custom song had PCM gaps or incorrect stereo samples at the loop boundary");

    LoopPcm one_shot;
    {
        const PostmixProbe observe(LoopPcm::record, &one_shot);
        SoundPlayback playback(fixture.root / wav, SoundGroup::music);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while (playback.update(1, false)) {
            check(std::chrono::steady_clock::now() < deadline, "Short one-shot music did not finish");
            SDL_Delay(5);
        }
    }
    check(one_shot.audible, "Short one-shot completed without playing");
}

struct RideLoopPcm {
    // Source frames inside plateaus, independent of postmix rate and buffer size.
    const std::array<int, 6>& positions;
    std::array<std::array<float, 2>, 6> samples{};
    std::size_t next = 0;
    double frame = 0;
    std::atomic<bool> done{false};

    static void SDLCALL record(void* target, const SDL_AudioSpec* spec, float* buffer, int bytes) {
        auto& pcm = *static_cast<RideLoopPcm*>(target);
        if (spec->channels != 2 || pcm.next == pcm.positions.size()) return;
        const double step = 44100. / spec->freq;
        const auto count = static_cast<std::size_t>(bytes) / sizeof(float);
        for (std::size_t i = 0; i < count; i += 2) {
            if (pcm.frame == 0 && std::abs(buffer[i]) < .05f) continue;
            if (pcm.frame >= pcm.positions[pcm.next]) {
                pcm.samples[pcm.next++] = {buffer[i], buffer[i + 1]};
                if (pcm.next == pcm.positions.size()) {
                    pcm.done.store(true, std::memory_order_release);
                    return;
                }
            }
            pcm.frame += step;
        }
    }

    bool matches(std::size_t point, float left, float right) const {
        constexpr float scale = (14.f / 64) / 32768; // 0.3 * 0.75, quantized.
        return std::abs(samples[point][0] - left * scale) < .001f &&
               std::abs(samples[point][1] - right * scale) < .001f;
    }
};

void ride_music_wrap(const Fixture& fixture, std::size_t block_frames, std::size_t tail_frames,
                     const std::array<int, 6>& positions, float carry_left, float carry_right) {
    constexpr auto key = "data/music/wrap.adp";
    auto tail = stereo_block(0xc0, block_frames);
    tail.resize(12 + tail_frames);
    std::fill_n(tail.end() - 7, 7, '\x77'); // End both channels at step index 56.
    fixture.write(key, stereo_block(0x40, block_frames) + tail);
    fixture.write("data/music/music_config.txt", R"(Music { filename = "data/music/wrap.adp"; volume = 0.3; };)");
    const Installation game(fixture.root);
    const auto play = [&](RideLoopPcm& pcm, std::string_view expected) {
        RideMusicCounters counters;
        const PostmixProbe observe(RideLoopPcm::record, &pcm);
        RideMusic ride(game, false, .75f, counters);
        check(ride.song() == expected, "Wrong ride music source for the ADP wrap");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!pcm.done.load(std::memory_order_acquire)) {
            check(std::chrono::steady_clock::now() < deadline, "No stereo output through two ride music wraps");
            ride.update();
            SDL_Delay(5);
        }
    };
    RideLoopPcm installed{positions}, custom{positions};
    play(installed, key);
    QSettings settings("boarderzone-native", "viewer");
    settings.setValue(ride_music_directory_key, QString::fromStdString((fixture.root / "data/music").string()));
    play(custom, "wrap.adp");
    settings.remove(ride_music_directory_key);

    for (const auto* pcm : {&installed, &custom})
        check(pcm->matches(0, 16384, 16384) && pcm->matches(1, -16384, -16384),
              "Ride music did not play the same intro and partial tail");
    // Decoding the first header as nibbles then zeroes settles at a
    // distinct left/right plateau. The next valid header restores the tail.
    const auto carry = [&](std::size_t point) { return installed.matches(point, carry_left, carry_right); };
    check(carry(2) && installed.matches(3, -16384, -16384) && carry(4) && carry(5),
          "Installed ride music lost the unfinished stereo block or its next header boundary");
    check(custom.matches(2, 16384, 16384) && custom.matches(3, 16384, 16384) &&
          custom.matches(4, -16384, -16384) && custom.matches(5, 16384, 16384),
          "Custom ride music did not restart the first block on both wraps");
}

void library(const Fixture& fixture) {
    fixture.write("data/Music/first.adp", song);
    fixture.write("data/Music/last.adp", song);
    fixture.write("data/Music/Menu.ADP", song);
    const auto music = "data/Music/music_config.txt";
    fixture.write(music, R"(
        Music { filename = "DATA\music\last.ADP"; track = "Last"; author = "Two";
                tracks = 0; halfpipe = 1; rate = 22050; volume = 0.3; };
        Music { filename = "data/music/absent.adp"; };
        Music { filename = "data/music/first.adp"; tracks = 1; halfpipe = 0; };
    )");
    fixture.write("data/Main_Menu/Sounds/Focus.au", "");
    fixture.write("data/Main_Menu/Sounds/Sound_Config.txt", R"(
        focused_sound = "Data/Main_Menu/Sounds/Focus.au"; focused_volume = 0.5;
    )");
    fixture.write("data/snd/announcer/Clip.au", "");
    fixture.write("data/snd/announcer/lines.txt", R"(
        // stock speech uses alternatives and literal clips, not assignments
        first { 2 OTHER "CLIP.au" }; };
        second { "Clip.au" }; // none { "clip.au" };
        alias { first };
    )");
    fixture.write("data/snd/akiko/test.au", "");
    fixture.write("data/snd/BOARD_SOUNDS/ice.au", "");
    const Installation game(fixture.root);
    const auto entries = sound_catalog(game);
    const auto playlist = music_playlist(game, PlaylistUse::race);
    check(playlist.size() == 3 && playlist[0].key == "data/music/last.adp" &&
          playlist[1].key.empty() && playlist[1].halfpipe && playlist[1].tracks &&
          playlist[2].key == "data/music/first.adp" && playlist[2].volume == .065f,
          "Race shuffle lost a missing slot or the default volume");
    const auto find = [&](std::string_view key) -> const SoundEntry& {
        const auto it = std::ranges::find(entries, key, &SoundEntry::key);
        if (it == entries.end()) throw std::runtime_error("Missing sound: " + std::string(key));
        return *it;
    };
    check(entries.size() == 7 && entries[0].key == "data/music/last.adp" &&
          entries[1].key == "data/music/first.adp", "playlist included missing songs or lost source order");
    const auto& last = entries.front();
    check(last.group == SoundGroup::music && last.label == "Last — Two" && last.volume == 0.3f &&
          last.halfpipe && !last.tracks && entries[1].tracks && !entries[1].halfpipe,
          "wrong playlist membership, label or gain");
    const auto& menu = find("data/music/menu.adp");
    check(!menu.halfpipe && !menu.tracks, "unlisted menu music added to races");
    const auto& focus = find("data/main_menu/sounds/focus.au");
    check(focus.label == "focused" && focus.volume == 0.5f, "missing menu action");
    const auto& clip = find("data/snd/announcer/clip.au");
    check(clip.group == SoundGroup::voices && clip.label == "first, second", "incorrect literal speech labels");
    check(find("data/snd/akiko/test.au").group == SoundGroup::voices &&
          find("data/snd/board_sounds/ice.au").group == SoundGroup::effects, "wrong volume group");

    MusicTrack track(game.require(last.key), last.music_rate);
    const std::array expected{-89, 99, -71, 95};
    check(track.rate == 22050 && std::ranges::equal(track.next(), expected) && track.next().empty(),
          "configured rate or final ADP frame");
    track.rewind();
    check(std::ranges::equal(track.next(), expected), "ADP loop lost its initial predictor");
    fixture.write(music, R"(
        Music { filename = "data/music/first.adp"; tracks = 0; };
        Music { };
        Music { filename = "data/music/menu.adp"; is_16_bit = 0; };
        Music { filename = "data/music/absent.adp"; };
        Music { filename = "data/music/last.adp"; halfpipe = 0; };
        Music { filename = "data/music/first.adp"; halfpipe = 0; rate = 16000; };
    )");
    const auto race = music_playlist(game, PlaylistUse::race);
    const auto browser = music_playlist(game, PlaylistUse::browser);
    check(race.size() == 6 && race[1].key.empty() && race[3].key.empty() &&
          race[2].key == "data/music/menu.adp" && race[2].music_rate == 44100 &&
          browser.size() == 4 && browser[1].key == race[2].key && browser[1].volume == .065f &&
          browser[1].music_rate == 44100 && browser[3].music_rate == 16000,
          "Configured menu song, missing slots, repeated file or stream defaults lost");
    RideMusicOrder order;
    order.reshuffle(race, 1);
    check(std::ranges::equal(order.pipes, std::array<std::size_t, 4>{1, 3, 0, 2}) &&
          std::ranges::equal(order.tracks, std::array<std::size_t, 5>{5, 1, 2, 3, 4}),
          "Ride shuffle changed membership, draw order or stable removal");

    auto retained = order;
    retained.reshuffle(race, 1);
    std::uint32_t retained_pipe = 1, retained_track = 1;
    check(select_ride_song(race, retained.pipes, retained_pipe, 1, true) == &race[2] &&
          select_ride_song(race, retained.tracks, retained_track, 1, true) == &race[5] &&
          select_ride_song(race, retained.tracks, retained_track, -1, true) == &race[4],
          "Same-level relaunch reshuffled config order rather than the prior lists");

    RideMusicOrder invalid{{0, 1, 2, race.size()}, {1, 2, 3, 4, 4}};
    invalid.reshuffle(race, 1);
    std::uint32_t invalid_pipe = 1, invalid_track = 1;
    check(select_ride_song(race, invalid.pipes, invalid_pipe, 1, true) == &race[3] &&
          select_ride_song(race, invalid.tracks, invalid_track, 1, true) == &race[1],
          "A transferred order with out-of-range or duplicate entries changed song selection");

    RideMusicCounters next;
    check(ride_music_enabled(game), "Missing game sound configuration disabled ride music");
    const auto config = "data/Sound_Config.txt";
    fixture.write(config, "enable_sound_system = 1; enable_music = 0;");
    const Installation configured(fixture.root);
    const bool enabled = ride_music_enabled(configured);
    check(!enabled && !select_ride_song(race, order.pipes, next.halfpipe, 1, enabled) &&
          !select_ride_song(race, order.tracks, next.tracks, 1, enabled) && next.halfpipe == 1 && next.tracks == 1,
          "Disabled music started a song or froze the independent playlist positions");
    fixture.write(config, "enable_sound_system = 0; mix_rate = 11025;");
    check(ride_music_enabled(configured), "Mixer options replaced the omitted music switch");
    // UINT32_MAX % 5 is zero, not the last slot of the slope list.
    check(select_ride_song(race, order.tracks, next.tracks, -1, true) == &race[5] && next.tracks == 0 &&
          select_ride_song(race, order.tracks, next.tracks, -1, true) == &race[4] &&
          select_ride_song(race, order.tracks, next.tracks, 1, true) == &race[5] && next.tracks == 0,
          "Previous song wrapped by playlist length instead of the unsigned cursor");
    check(!select_ride_song(race, {}, next.halfpipe, -1, true) && next.halfpipe == 1 &&
          select_ride_song(race, order.pipes, next.halfpipe, 1, true) == &race[3] && next.halfpipe == 2,
          "An empty playlist moved the cursor or an unresolved slot was skipped");
    fixture.write(config, "enable_music = 2;");
    reject([&] { ride_music_enabled(configured); }, "Invalid music flag");

    fixture.write(music, R"(Music { filename = ""; };)");
    reject([&] { music_playlist(game, PlaylistUse::race); }, "Invalid game path");
    fixture.write(music, R"(Music { is_16_bit = 2; };)");
    reject([&] { music_playlist(game, PlaylistUse::race); }, "Invalid music flag");
    fixture.write(music, R"(Music { filename = "data/music/absent.adp"; rate = 0; };)");
    reject([&] { sound_catalog(game); }, "sample rate");
    fixture.write(music, R"(Music { filename = "../outside.adp"; };)");
    reject([&] { sound_catalog(game); }, "Unsafe game path");
    fixture.write(music, R"(Music { filename = "data/music/first.adp"; rate = 0; };)");
    reject([&] { sound_catalog(game); }, "sample rate");
}
void configured_mono_music(const Fixture& fixture) {
    constexpr auto mono_key = "data/music/mono.adp";
    constexpr auto stereo_key = "data/music/stereo.adp";
    auto mono = mono_song;
    mono.resize(1024, '\0');
    fixture.write(mono_key, mono);
    auto stereo = song;
    stereo.resize(1024, '\0');
    fixture.write(stereo_key, stereo);
    fixture.write("data/music/music_config.txt", R"(
        Music { filename = "data/music/mono.adp"; stereo = 0; rate = 32000; };
        Music { filename = "data/music/stereo.adp"; halfpipe = 0; };
    )");
    const Installation game(fixture.root);
    const auto catalog = sound_catalog(game);
    const auto preview = std::ranges::find(catalog, std::string_view{mono_key}, &SoundEntry::key);
    check(preview != catalog.end(), "Configured mono music is missing from the sound browser");
    {
        SoundPlayback clip(game.require(preview->key), *preview);
        check(clip.channels() == 1 && clip.rate() == 32000, "Preview ignored the mono song's layout or rate");
    }

    RideMusicCounters counters;
    RideMusic ride(game, true, .75f, counters);
    check(ride.song() == mono_key, "Halfpipe did not play the configured mono song");
    ride.change(1);
    const auto first = ride.song();
    ride.change(1);
    const auto second = ride.song();
    check((first == mono_key && second == stereo_key) || (first == stereo_key && second == mono_key),
          "Next did not play both songs in the mixed-layout slope list");
    ride.change(-1);
    check(ride.song() == first, "Prev did not reopen the previous mixed-layout song");
}

void ride_music(const Fixture& fixture) {
    constexpr auto config = "data/music/music_config.txt";
    constexpr auto fallback = "data/snd/error_music.adp";
    auto padded_song = song;
    padded_song.resize(1024, '\0');
    fixture.write(config, R"(
        Music { filename = "data/music/slope.adp"; halfpipe = 0; };
        Music { filename = "data/music/missing.adp"; halfpipe = 0; };
        Music { filename = "data/music/pipe.adp"; tracks = 0; };
    )");
    {
        struct MissingWarnings {
            std::ostringstream output;
            std::streambuf* previous = std::cerr.rdbuf(output.rdbuf());
            ~MissingWarnings() { std::cerr.rdbuf(previous); }
        } warnings;
        const Installation game(fixture.root);
        RideMusicCounters counters;
        RideMusic ride(game, false, .75f, counters);
        check(ride.can_change() && ride.song().empty() && counters.tracks == 1,
              "All-missing downhill slots hid the controls or started a song");
        const auto first = warnings.output.str();
        ride.change(1);
        check(ride.song().empty() && counters.tracks == 2,
              "Next did not consume the silent selection");
        const auto second = warnings.output.str().substr(first.size());
        constexpr auto slope = "data/music/slope.adp";
        constexpr auto missing = "data/music/missing.adp";
        check(first.contains("data/snd/error_music.adp is also missing") &&
              second.contains("data/snd/error_music.adp is also missing") &&
              ((first.contains(slope) && !first.contains(missing) && second.contains(missing) && !second.contains(slope)) ||
               (first.contains(missing) && !first.contains(slope) && second.contains(slope) && !second.contains(missing))),
              "Warnings did not identify each selected missing song and absent fallback");
        ride.change(-1);
        check(ride.song().empty() && counters.tracks == 1,
              "Previous did not consume the silent selection");
    }

    fixture.write("data/music/slope.adp", padded_song);
    fixture.write("data/music/pipe.adp", padded_song);
    const auto gapped = [&](std::string_view missing) {
        const Installation game(fixture.root);
        RideMusicCounters counters;
        RideMusic ride(game, true, .75f, counters);
        check(ride.can_change() && ride.song() == "data/music/pipe.adp" &&
              counters.halfpipe == 1 && counters.tracks == 0,
              "The Halfpipe start opened the downhill list");
        ride.change(-1);
        const auto first = ride.song();
        check(counters.tracks == UINT32_MAX, "First Prev from Halfpipe did not wrap the downhill cursor");
        ride.change(1);
        const auto second = ride.song();
        constexpr std::string_view slope = "data/music/slope.adp";
        check(((first == slope && second == missing) || (first == missing && second == slope)) &&
              counters.tracks == 0 && counters.halfpipe == 1,
              "Pause commands did not cycle the playable and missing downhill slots");
        ride.change(1);
        check(ride.song() == first, "The downhill loop did not return to its first slot");
    };
    gapped("");
    auto mono = mono_song;
    mono.resize(1024, '\0');
    fixture.write(fallback, mono);
    gapped(fallback);
    {
        SoundPlayback clip(fixture.root / fallback, AdpLayout::mono, 16000);
        check(clip.channels() == 1 && clip.rate() == 16000, "Missing-song playback lost its original format");
    }

    fixture.write("data/sound_config.txt", "enable_music = 0;");
    {
        const Installation game(fixture.root);
        RideMusicCounters counters;
        RideMusic ride(game, false, .75f, counters);
        check(ride.can_change() && ride.song().empty() && counters.tracks == 1,
              "Disabled music froze the initial cursor or started a stream");
        ride.change(1);
        check(ride.song().empty() && counters.tracks == 2,
              "Disabled music froze Next or started an original or fallback stream");
    }

    fixture.write("custom/first.adp", padded_song);
    fixture.write("custom/second.adp", padded_song);
    QSettings settings("boarderzone-native", "viewer");
    settings.setValue(ride_music_directory_key, QString::fromStdString((fixture.root / "custom").string()));
    RideMusicCounters original{7, 11, {{2}, {1, 0}}};
    {
        const Installation game(fixture.root);
        RideMusic muted(game, false, .75f, original);
        check(muted.can_change() && muted.song().empty(), "Custom music bypassed the installed music switch");
        muted.change(1);
        check(muted.song().empty(), "Next started custom music while music was disabled");
        muted.change(-1);
        check(muted.song().empty(), "Previous started custom music while music was disabled");
    }
    fixture.write("data/sound_config.txt", "enable_music = 1;");
    const Installation game(fixture.root);
    RideMusic custom(game, false, .75f, original);
    const auto first = custom.song();
    custom.change(1);
    const auto second = custom.song();
    check((first == "first.adp" && second == "second.adp") || (first == "second.adp" && second == "first.adp"),
          "Custom Next selected original music instead of the other custom song");
    custom.change(-1);
    check(custom.song() == first && original.tracks == 7 && original.halfpipe == 11 &&
          std::ranges::equal(original.order.pipes, std::array<std::size_t, 1>{2}) &&
          std::ranges::equal(original.order.tracks, std::array<std::size_t, 2>{1, 0}),
          "Custom playback changed the original playlist order or cursor");
}

void cd_ride_music(const Fixture& fixture) {
    constexpr std::size_t sector = 2352;
    const auto sheet = fixture.root / "disc/ride music.cue";
    const auto bin = fixture.root / "disc/ride image.bin";
    auto image = std::string(8 * sector, '\x11');
    std::fill_n(image.begin() + 2 * sector, 2 * sector, '\x22');
    std::fill_n(image.begin() + 5 * sector, 3 * sector, '\x33');
    fixture.write("disc/ride image.bin", image);
    fixture.write("disc/ride music.cue", R"(FILE "ride image.bin" BINARY
  TRACK 01 MODE1/2352
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    INDEX 01 00:00:02
  TRACK 03 AUDIO
    INDEX 00 00:00:04
    INDEX 01 00:00:05
)");
    fixture.write("disc/empty track.cue", R"(FILE "ride image.bin" BINARY
  TRACK 01 AUDIO
    INDEX 01 00:00:08
)");
    fixture.write("disc/neighbor.adp", song);
    reject([&] { MusicDirectory invalid(fixture.root / "disc/empty track.cue"); }, "");

    const MusicDirectory disc(sheet);
    const auto tracks = disc.playlist();
    check(tracks.size() == 2 && tracks[0].key == "Track 02" && tracks[1].key == "Track 03",
          "Mixed disc exposed a data track or neighboring ADP, or renumbered its audio");
    reject([&] { disc.require("Track 01"); }, "missing");
    const auto canonical_bin = fs::canonical(bin);
    constexpr std::array offsets{2 * sector, 5 * sector};
    constexpr std::array sizes{2 * sector, 3 * sector};
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        const auto& track = tracks[i];
        check(track.group == SoundGroup::music && track.tracks && track.halfpipe &&
              track.volume == .3f && track.music_rate == 44100 && track.music_stereo &&
              track.label.starts_with("CD audio"),
              "CD audio lost its format, ride membership, gain or label");
        check(track.cd_audio.offset == offsets[i] && track.cd_audio.size == sizes[i],
              "CD audio range included data or a pregap, or cut off PCM");
        const auto& file = disc.require(track.key);
        check(file == canonical_bin, "CD tracks did not resolve to the selected disc's BIN");
        SoundPlayback playback(file, track);
        check(playback.rate() == 44100 && playback.channels() == 2 && playback.update(.3f, true),
              "CD audio did not loop as stereo PCM on the dummy device");
    }

    constexpr auto stock = "data/music/stock.adp";
    constexpr auto fallback = "data/snd/error_music.adp";
    auto adp = mono_song;
    adp.resize(1024, '\0');
    fixture.write(fs::path("game") / stock, adp);
    fixture.write(fs::path("game") / fallback, adp);
    fixture.write("game/data/music/music_config.txt", R"(
        Music { filename = "data/music/stock.adp"; track = "Stock"; stereo = 0; rate = 32000; };
    )");
    const Installation game(fixture.root / "game");
    QSettings settings("boarderzone-native", "viewer");
    settings.setValue(ride_music_directory_key, QString::fromStdString(sheet.string()));

    const auto previews = sound_catalog(game);
    check(previews.size() == 2 && previews.front().key == stock && previews.front().label == "Stock" &&
          previews.back().key == fallback, "Selecting CD audio changed the installed sound browser");
    {
        SoundPlayback preview(game.require(previews.front().key), previews.front());
        check(preview.rate() == 32000 && preview.channels() == 1 && preview.update(.3f, false),
              "Selecting CD audio changed the original mono ADP preview");
    }

    const RideMusicCounters original{7, 11, {{2}, {1, 0}}};
    auto counters = original;
    const auto is_cd = [&](std::string_view key) { return std::ranges::find(tracks, key, &SoundEntry::key) != tracks.end(); };
    const auto moved = fixture.root / "disc/moved.bin";
    for (const bool halfpipe : {false, true}) {
        RideMusic ride(game, halfpipe, .75f, counters);
        check(ride.can_change() && is_cd(ride.song()), "Ride did not start CD audio instead of installed ADP");
        // Pause commands cycle the slope order even in Halfpipe, whose starting order can differ.
        ride.change(1);
        const auto first = ride.song();
        ride.change(1);
        check(is_cd(first) && is_cd(ride.song()) && ride.song() != first, "Next did not cycle both CD tracks");
        ride.change(-1);
        check(ride.song() == first, "Previous did not reopen the first CD track");
        if (halfpipe) {
            fs::rename(bin, moved);
            fs::create_symlink(moved, bin);
            ride.change(1);
            check(ride.song().empty(), "Replaced CD audio was played or fell back to installed ADP");
        }
        check(counters.tracks == original.tracks && counters.halfpipe == original.halfpipe &&
              counters.order.tracks == original.order.tracks && counters.order.pipes == original.order.pipes,
              "CD music changed the original playlist order or cursor");
    }
    reject([&] { disc.require(tracks.front().key); }, "replaced");
    fs::remove(bin);
    fs::rename(moved, bin);
    fs::resize_file(bin, sector);
    reject([&] { SoundPlayback invalid(disc.require(tracks.front().key), tracks.front()); },
           "CD audio sector range exceeds image");
    settings.remove(ride_music_directory_key);
}

void failed_ride_music() {
    using namespace boarder;
    music_counters("village/day") = {5, 3, {.pipes = {2, 1}, .tracks = {1, 4, 0}}};
    set_ride_sound_phase(2);
    remember_music_position({{"music", music_position()}});

    music_counters("alpine/night") = {7, 4, {.pipes = {0}, .tracks = {2, 1}}};
    set_ride_sound_phase(1);
    restore_music_position();

    const auto& retry = music_counters("village/day");
    check(retry.tracks == 5 && retry.halfpipe == 3 && retry.order.pipes == std::vector<std::size_t>{2, 1} &&
              retry.order.tracks == std::vector<std::size_t>{1, 4, 0} && ride_sound_phase() == 2,
          "A failed ride discarded the last completed ride's music position");
}
} // namespace

int main(int argc, char** argv) {
    try {
        QCoreApplication app(argc, argv);
        const Fixture settings;
        const auto path = QString::fromStdString(settings.root.string());
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, path);
        QSettings::setPath(QSettings::NativeFormat, QSettings::SystemScope, path);
        menu_music_availability(Fixture{});
        check(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE),
              "Cannot select silent test device");
        menu_music_muted_start(Fixture{});
        pcm();
        library(Fixture{});
        menu_sample_mix();
        menu_sounds(Fixture{});
        wave_streams(Fixture{});
        custom_music(Fixture{});
        short_music_loops(Fixture{});
        // Two refills: carry starts at 1268 and 2280; custom restarts at 1268 and 2536.
        ride_music_wrap(Fixture{}, 1012, 256, {512, 1140, 1700, 2140, 2410, 2800}, -4340, 9743);
        // One tiled refill: carry starts at 640 and 1120; custom restarts at 640 and 1280.
        ride_music_wrap(Fixture{}, 480, 160, {240, 560, 800, 1040, 1220, 1360}, -4876, 1657);
        configured_mono_music(Fixture{});
        cd_ride_music(Fixture{});
        ride_music(Fixture{});
        failed_ride_music();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
