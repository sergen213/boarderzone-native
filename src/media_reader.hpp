#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace boarder::media {
std::string media_bytes(const std::filesystem::path& path);

// HMG_BNI 10004ab0 uppercases both sides before comparing bone names.
struct BoneNameLess {
    bool operator()(std::string_view left, std::string_view right) const {
        return std::ranges::lexicographical_compare(left, right, {}, uppercase, uppercase);
    }

    static bool equal(std::string_view left, std::string_view right) {
        return std::ranges::equal(left, right, {}, uppercase, uppercase);
    }

private:
    static unsigned char uppercase(unsigned char byte) {
        return byte >= 'a' && byte <= 'z' ? byte - ('a' - 'A') : byte;
    }
};

// Validated views borrow their backing bytes. Keep the file string alive while
// using the names, tracks or parts. Do not expand every key into a transform.
struct Key {
    float time;
    std::array<float, 6> transform; // Euler XYZ, translation XYZ
};
struct Track {
    std::string_view name, parent;
    bool root;
    std::string_view keys;
    Key key(std::uint32_t index) const;
};
struct Sequence {
    float duration, last_key_time;
    std::uint32_t keys_per_bone;
    std::vector<Track> tracks;
};
Sequence read_skl(std::string_view bytes);

struct Influence {
    std::uint32_t bone;
    std::array<float, 3> offset;
    float weight;
    std::uint32_t vertex;
};
struct SkinPart {
    std::string_view name;
    std::uint32_t vertices, influences;
    std::string_view records;
    Influence influence(std::uint32_t index) const;
};
struct Skin {
    std::vector<std::string_view> bones;
    std::vector<SkinPart> parts;
};
Skin read_skn(std::string_view bytes);
} // namespace boarder::media
