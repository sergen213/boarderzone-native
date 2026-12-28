#include "music.hpp"
#include "ride_music.hpp"
#include "sound.hpp"
#include "wave_track.hpp"

#include <QCoreApplication>
#include <QSettings>
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>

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
    auto pairs = read_au(stereo);
    check(pairs.channels == 2 && pairs.rate == 22050, "stereo header");
    check(pairs.decode(std::span(data).first(1)).empty(), "consumed half a frame");
    check(std::ranges::equal(pairs.decode(std::span(data).first(3)), std::array{32124, -32124}),
          "wrong interleave or odd output length");
    check(std::ranges::equal(pairs.decode(data), std::array{-8, 8}), "missing final exported stereo pair");
    const auto padded = header + "\x01none\0\xff\x80\x00\x7e"s;
    check(std::ranges::equal(read_au(padded).decode(data), std::array{0, 32124, -32124}),
          "played a mono trailer as PCM");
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
        SoundPlayback pcm(folder.require(songs[0].key), songs[0].group);
        check(pcm.output_warning().empty(), "Named dummy output fell back to the default");
        check(pcm.rate() == 48000 && pcm.channels() == 2 && pcm.update(.3f, true),
              "Custom WAV ignored source format or failed to loop");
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
    const RideMusicOrder pipe(race, true, 1), slope(race, false, 1);
    check(std::ranges::equal(pipe.pipes, std::array{&race[1], &race[3], &race[0], &race[2]}) &&
          std::ranges::equal(pipe.tracks, std::array{&race[5], &race[1], &race[2], &race[3], &race[4]}) &&
          slope.tracks == pipe.tracks, "Ride shuffle changed membership, draw order or stable removal");

    RideMusicCounters next;
    check(ride_music_enabled(game), "Missing game sound configuration disabled ride music");
    const auto config = "data/Sound_Config.txt";
    fixture.write(config, "enable_sound_system = 1; enable_music = 0;");
    const Installation configured(fixture.root);
    const bool enabled = ride_music_enabled(configured);
    check(!enabled && !select_ride_song(pipe.pipes, next.halfpipe, 1, enabled) &&
          !select_ride_song(pipe.tracks, next.tracks, 1, enabled) && next.halfpipe == 1 && next.tracks == 1,
          "Disabled music started a song or froze the independent playlist positions");
    fixture.write(config, "enable_sound_system = 0; mix_rate = 11025;");
    check(ride_music_enabled(configured), "Mixer options replaced the omitted music switch");
    // UINT32_MAX % 5 is zero, not the last slot of the slope list.
    check(select_ride_song(slope.tracks, next.tracks, -1, true) == &race[5] && next.tracks == 0 &&
          select_ride_song(slope.tracks, next.tracks, -1, true) == &race[4] &&
          select_ride_song(slope.tracks, next.tracks, 1, true) == &race[5] && next.tracks == 0,
          "Previous song wrapped by playlist length instead of the unsigned cursor");
    check(!select_ride_song(slope.pipes, next.halfpipe, -1, true) && next.halfpipe == 1 &&
          select_ride_song(pipe.pipes, next.halfpipe, 1, true) == &race[3] && next.halfpipe == 2,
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
        const Installation game(fixture.root);
        RideMusicCounters counters;
        RideMusic ride(game, false, .75f, counters);
        check(ride.can_change() && ride.song().empty() && counters.tracks == 1,
              "All-missing downhill slots hid the controls or started a song");
        ride.change(1);
        check(ride.song().empty() && counters.tracks == 2,
              "Next did not consume the silent selection");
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
    auto mono = "\x17\x42\x00\x04\x60\x03\x00\x00\x00\x79"s;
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
    const Installation game(fixture.root);
    RideMusicCounters original{7, 11};
    RideMusic custom(game, false, .75f, original);
    const auto first = custom.song();
    custom.change(1);
    const auto second = custom.song();
    check((first == "first.adp" && second == "second.adp") || (first == "second.adp" && second == "first.adp"),
          "Custom Next selected original music instead of the other custom song");
    custom.change(-1);
    check(custom.song() == first && original.tracks == 7 && original.halfpipe == 11,
          "Custom playback changed an original playlist cursor");
}
} // namespace

int main(int argc, char** argv) {
    try {
        QCoreApplication app(argc, argv);
        const Fixture settings;
        const auto path = QString::fromStdString(settings.root.string());
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, path);
        QSettings::setPath(QSettings::NativeFormat, QSettings::SystemScope, path);
        check(setenv("SDL_AUDIO_DRIVER", "dummy", 1) == 0, "Cannot select silent test device");
        pcm();
        library(Fixture{});
        menu_sample_mix();
        menu_sounds(Fixture{});
        wave_streams(Fixture{});
        custom_music(Fixture{});
        ride_music(Fixture{});
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
