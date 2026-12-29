#include "cd_track.hpp"

#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

#include <sys/stat.h>

namespace {
namespace fs = std::filesystem;
using boarder::CueRange;
using boarder::detail::CdTrack;
constexpr std::size_t sector_bytes = 2352;
constexpr std::size_t sector_samples = 588 * 2;
constexpr unsigned image_sectors = 23;

void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

void reject(auto action, const char* reason) {
    try { action(); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error(reason);
}

struct Fixture {
    fs::path root;
    Fixture() {
        auto pattern = (fs::canonical(fs::temp_directory_path()) / "boarderzone-cd-XXXXXX").string();
        require(mkdtemp(pattern.data()), "Cannot create private CD fixture folder");
        root = pattern;
    }
    ~Fixture() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};

std::int16_t sample_at(std::size_t sector, std::size_t index) {
    constexpr std::array<std::int16_t, 8> endian{0x1201, -2, 0x007f, -32768, 32767, -256, 0, 1};
    if (sector == 1 && index < endian.size()) return endian[index];
    return static_cast<std::int16_t>(static_cast<int>(sector * 1301 + index) - 17000);
}

void write_image(const fs::path& file) {
    std::ofstream output(file, std::ios::binary);
    std::array<unsigned char, sector_bytes> bytes;
    for (unsigned sector = 0; sector < image_sectors; ++sector) {
        for (std::size_t i = 0; i < sector_samples; ++i) {
            const auto value = static_cast<std::uint16_t>(sample_at(sector, i));
            bytes[2 * i] = static_cast<unsigned char>(value);
            bytes[2 * i + 1] = static_cast<unsigned char>(value >> 8);
        }
        output.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }
    output.close();
    require(bool(output), "Cannot write synthetic CD image");
}

CueRange sectors(std::uint64_t first, std::uint64_t count) {
    return {first * sector_bytes, count * sector_bytes, count * sector_bytes};
}

void check_samples(std::span<const std::int16_t> samples, std::size_t start) {
    require(!samples.empty() && samples.size() % sector_samples == 0, "Returned a partial CD audio sector");
    for (std::size_t i = 0; i < samples.size(); ++i)
        require(samples[i] == sample_at((start + i) / sector_samples, (start + i) % sector_samples),
                "Read wrong sector or changed little-endian stereo sample order or sign");
}

void playback(const fs::path& file) {
    CdTrack single(file, sectors(1, 1));
    require(single.rate == 44100 && single.channels == 2, "Wrong CD audio format");
    const auto one = single.next();
    require(one.size() == sector_samples, "Read outside a single middle sector");
    check_samples(one, sector_samples);
    require(single.next().empty(), "Read adjacent track after single sector");

    constexpr unsigned first = 2, count = image_sectors - 3;
    CdTrack multiple(file, sectors(first, count));
    std::size_t consumed = 0;
    unsigned blocks = 0;
    for (auto block = multiple.next(); !block.empty(); block = multiple.next()) {
        require(block.size() <= count * sector_samples - consumed, "Read adjacent track after multiple blocks");
        check_samples(block, first * sector_samples + consumed);
        consumed += block.size();
        ++blocks;
    }
    require(blocks > 1 && consumed == count * sector_samples, "Did not stream the entire multi-block track");
    require(multiple.next().empty(), "Reading again after track end returned data");
    multiple.rewind();
    check_samples(multiple.next(), first * sector_samples);
    multiple.rewind();
    check_samples(multiple.next(), first * sector_samples);

    CdTrack tail(file, sectors(image_sectors - 1, 1));
    check_samples(tail.next(), (image_sectors - 1) * sector_samples);
    require(tail.next().empty(), "Track ending exactly at image EOF did not finish");
}

void bad_sources(const fs::path& file) {
    constexpr auto max_sectors = std::numeric_limits<std::uint64_t>::max() / sector_bytes;
    for (const auto range : {sectors(0, 0), CueRange{1, sector_bytes, sector_bytes},
                             CueRange{0, sector_bytes - 1, sector_bytes - 1}, CueRange{0, sector_bytes, 1},
                             sectors(image_sectors, 1), sectors(image_sectors - 1, 2), sectors(max_sectors, 1),
                             sectors(1, max_sectors)})
        reject([&] { CdTrack track(file, range); }, "Accepted an invalid CD audio sector range");

    const auto root = file.parent_path();
    const auto link = root / "image-link.bin";
    const auto aliased_dir = root / "aliased-dir";
    const auto fifo = root / "pipe.bin";
    fs::create_symlink(file.filename(), link);
    fs::create_directory_symlink(".", aliased_dir);
    require(mkfifo(fifo.c_str(), 0600) == 0, "Cannot make test FIFO");
    for (const auto& bad : {link, aliased_dir / file.filename(), root, fifo})
        reject([&] { CdTrack track(bad, sectors(0, 1)); }, "Accepted a symlink or nonregular image");
}

void truncated_image(const fs::path& file) {
    constexpr auto first = 2U;
    CdTrack track(file, sectors(first, image_sectors - first));
    const auto block = track.next();
    const auto consumed = block.size();
    require(consumed < (image_sectors - first) * sector_samples, "Test track did not stream in blocks");
    fs::resize_file(file, first * sector_bytes + block.size_bytes() + 17);
    reject([&] { track.next(); }, "Returned partial PCM from an image truncated during playback");
    write_image(file);
    check_samples(track.next(), first * sector_samples + consumed);
    track.rewind();
    fs::resize_file(file, first * sector_bytes + 17);
    reject([&] { track.next(); }, "Rewound into a truncated sector without reporting a short read");
    write_image(file);
    check_samples(track.next(), first * sector_samples);
}
} // namespace

int main() {
    try {
        Fixture fixture;
        const auto file = fixture.root / "disc.bin";
        write_image(file);
        playback(file);
        bad_sources(file);
        truncated_image(file);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
