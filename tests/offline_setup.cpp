#include "offline_setup.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace std::string_literals;

void require(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}

struct Fixture {
    fs::path root;
    Fixture() {
        auto pattern = (fs::temp_directory_path() / "boarderzone-inno-XXXXXX").string();
        require(mkdtemp(pattern.data()), "Cannot create private test folder");
        root = pattern;
    }
    ~Fixture() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};

std::string word(std::uint32_t value) {
    std::string result;
    for (int shift = 0; shift < 32; shift += 8) result += static_cast<char>(value >> shift);
    return result;
}

std::string with_crc(const std::string& data) {
    std::uint32_t crc = 0xffffffff;
    for (unsigned char byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (crc & 1 ? 0xedb88320 : 0);
    }
    return word(~crc) + data;
}

std::string block(const std::string& data) {
    return with_crc(word(data.size() + 4) + '\0') + with_crc(data);
}

// Plain Inno 4.2.5 headers and a stored data slice. No PE loader, machine
// code, Windows compiler, third-party installer or original game files.
void split_package(const fs::path& source, const fs::path& slice) {
    std::string version = "Inno Setup Setup Data (4.2.5)";
    version.resize(64);
    std::string header(27 * 4 + 32, '\0'); // empty strings and lead byte table
    header.append(7 * 4, '\0');
    header += word(1) + word(1); // one file and one data record
    header.append(7 * 4 + 20 + 16 + 16 + 8 + 8, '\0'); // remaining counts, OS, colors, password, space
    header += word(1); // slices per disk
    header.append(8 + 6, '\0'); // enums and flags (stored compression)
    const std::string name = "{app}\\Data\\example.txt";
    header += word(0) + word(name.size()) + name;
    header.append(7 * 4 + 20 + 16 + 2 + 4 + 1, '\0'); // file attributes, conditions and type
    header.append(8, '\0'); // empty wizard images
    std::string record = word(0) + word(0) + word(12); // slice range and chunk start
    record.append(8, '\0'); // file offset in chunk
    record += word(3) + word(0) + word(3) + word(0); // file and chunk sizes
    record += "\x90\x01\x50\x98\x3c\xd2\x4f\xb0\xd6\x96\x3f\x7d\x28\xe1\x7f\x72"s; // MD5 of abc
    record += word(0xd53e8000) + word(0x019db1de); // Unix epoch
    record.append(9, '\0'); // version and flags
    std::ofstream(source, std::ios::binary) << version << block(header) << block(record);
    std::ofstream(slice, std::ios::binary) << "idska32\x1a" << word(19) << "zlb\x1a" << "abc";
}

void exercise() {
    Fixture fixture;
    auto source = fixture.root / "--sétup (1).EXE", output = fixture.root / "out";
    auto slice = fixture.root / "--Sétup (1)-1.BIN";
    auto rejected = [&](std::string_view reason, std::uintmax_t limit = 3, const boarder::Progress& progress = {}) {
        try {
            boarder::extract_offline_setup(source, output, limit, progress);
            throw std::logic_error("Invalid installer succeeded");
        } catch (const std::runtime_error& error) {
            require(std::string_view(error.what()).contains(reason), "Unexpected failure: " + std::string(error.what()));
        }
        require(!fs::exists(output), "Failed extraction left output behind");
    };
    fs::create_symlink(slice, source);
    rejected("regular file");
    fs::remove(source);
    split_package(source, slice);
    rejected("cancelled", 3, [](auto, auto) { return false; });
    fs::create_symlink(source, fixture.root / "--sétup (1)-2.bin");
    rejected("regular file");
    fs::remove(fixture.root / "--sétup (1)-2.bin");
    fs::create_symlink(source, fixture.root / "--sétup (1)-1-other.bin");
    if (!fs::exists("/usr/bin/bwrap") || !fs::exists("/usr/bin/innoextract")) {
        rejected("bubblewrap");
        return;
    }
    rejected("limit", 2);
    std::uintmax_t last = 0;
    boarder::extract_offline_setup(source, output, 3, [&](auto, auto bytes) { last = bytes; return true; });
    std::string text;
    std::ifstream(output / "app/Data/example.txt") >> text;
    require(text == "abc" && last == 3, "Failed to extract split installer data");
    try {
        boarder::extract_offline_setup(source, output, 3, {});
        throw std::logic_error("Reused an existing installer output folder");
    } catch (const std::runtime_error&) {
        require(fs::file_size(output / "app/Data/example.txt") == 3, "Existing output was removed");
    }
    fs::remove_all(output);
    rejected("cancelled", 3, [](auto, auto bytes) { return bytes == 0; });
    std::ofstream(slice, std::ios::binary | std::ios::in | std::ios::out).seekp(16) << "bad";
    rejected("installer");
    fs::remove(slice);
    rejected("installer");
    std::ofstream(source) << "not an installer";
    rejected("installer");
}
} // namespace

int main() {
    try { exercise(); }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
