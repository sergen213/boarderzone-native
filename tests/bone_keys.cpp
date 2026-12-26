#include "bone_keys.hpp"
#include "media_reader.hpp"

#include <bit>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using boarder::media::Key;

std::vector<std::uint32_t> reduce(std::initializer_list<Key> frames) {
    std::string bytes;
    const auto number = [&](float value) {
        const auto bits = std::bit_cast<std::uint32_t>(value);
        for (int i = 0; i < 4; ++i) bytes.push_back(static_cast<char>(bits >> (8 * i)));
    };
    for (const auto& key : frames) {
        number(key.time);
        for (const auto value : key.transform) number(value);
    }
    return boarder::rider_bone_keys({"bone", "parent", false, bytes}, static_cast<std::uint32_t>(frames.size()));
}

void expect(std::initializer_list<Key> frames, const std::vector<std::uint32_t>& indices, const char* reason) {
    if (reduce(frames) != indices) throw std::runtime_error(reason);
}

Key moved(float time, float x, float y = 0, float z = 0) { return {time, {0, 0, 0, x, y, z}}; }
Key turned(float time, float angle) { return {time, {0, 0, angle, 0, 0, 0}}; }

void exercise() {
    expect({moved(0, 1), moved(1, 1)}, {0, 1}, "Lost duplicate endpoint");
    expect({moved(0, 0), moved(.25f, 1), moved(1, 4), moved(2, 8)}, {0, 3},
           "Linear motion must use actual key times and retry the left key");
    expect({moved(0, 0), moved(1, .07f), moved(2, .03f), moved(3, .08f)}, {0, 1, 3},
           "Reconsidered a previously retained key");
    expect({moved(0, 0), moved(1, .03f, .03f, .03f), moved(2, 0)}, {0, 1, 2},
           "Position tolerance must use all three axes");
    // The last float below .05 passes; the squared norm at .05 rounds up.
    expect({moved(0, 0), moved(1, .049999997f), moved(2, 0)}, {0, 2}, "Rejected motion within tolerance");
    expect({moved(0, 0), moved(1, .05f), moved(2, 0)}, {0, 1, 2}, "Rounded the square root to float");
    expect({turned(0, 0), turned(1, .017f), turned(2, 0)}, {0, 2}, "Rejected a small rotation");
    expect({turned(0, 0), turned(1, .019f), turned(2, 0)}, {0, 1, 2}, "Missed a rotation-only key");
    // At a quarter of the interval nlerp gives about .467 rad, not .5 as in slerp.
    expect({turned(0, 0), turned(1, .467f), turned(4, 2)}, {0, 2}, "Did not nlerp by key time");
    // Either side of the negative 120-degree trace branch, the decoded quaternions
    // have opposite signs even though the orientations differ by just .01 radians.
    expect({turned(0, -2.09f), turned(1, -2.10f), turned(2, -2.09f)}, {0, 1, 2},
           "Compared absolute rather than signed quaternion dot");
    try {
        reduce({moved(0, 0)});
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("Accepted a one-frame rider clip");
}
} // namespace

int main() {
    try {
        exercise();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
