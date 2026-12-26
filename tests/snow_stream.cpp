#include "snow_stream.hpp"
#include <initializer_list>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void require(bool condition, const char* why) {
    if (!condition) throw std::runtime_error(why);
}

StreamConfig settings() {
    return StreamConfig::load(parse_settings("stream", R"(
        thingie_enabled=1; max_columns=6; rows=2; texture_columns=4;
        min_speed_ramp=3; max_speed_ramp=5; stream_emitting_threshold=.5;
        board_side_normal_amount=1; board_direction_amount=0; velocity_direction_amount=0;
        canting_stream_percentage=1; canting_stream_len=2;
    )"));
}

// No launch velocity along z: the source coordinate identifies a column
// even after another strip reuses slots on either side of it.
void emit(SnowStream& stream, float z, bool airborne = false) {
    const DustSource source{{0,0,z},{0,0,16},{1,0,0},{0,0,1},{0,1,0},1,1,false};
    stream.step(airborne, &source);
}

struct Visible {
    float z;
    unsigned phase;
    bool first = false, dead = false;
};

void expect(const SnowStream& stream, std::initializer_list<Visible> expected, const char* why) {
    auto next = expected.begin();
    stream.visit([&](bool first, unsigned phase, const StreamOpacity& opacity, std::span<const StreamPoint> points) {
        require(points.size() == 3 && points.front().position.x > 0, "Missing row or unmoved birth");
        require(next != expected.end() && first == next->first && phase == next->phase &&
                points.front().position.z == next->z && points.back().position.z == next->z &&
                (opacity.bottom == 0 && opacity.top == 0) == next->dead, why);
        ++next;
    });
    require(next == expected.end(), why);
}

void breaks() {
    SnowStream stream(settings());
    for (int repeat = 0; repeat < 2; ++repeat) {
        emit(stream, 1, true);
        expect(stream, {}, "A singleton cannot draw");
        emit(stream, 2);
        emit(stream, 3, true);
        expect(stream, {{3,5,true},{2,6}}, "Singleton break reseeded the phase or split one tick early");
        emit(stream, 4);
        expect(stream, {{3,5,true},{2,6}}, "A new singleton hid the previous strip");
        emit(stream, 5, true);
        emit(stream, 6);
        emit(stream, 7, true);
        expect(stream, {{7,7,true},{6,8},{5,1,true},{4,2},{3,5,true},{2,6}},
               "Strip order, global phase wrap or column ordinal");
        emit(stream, 8);
        expect(stream, {{8,6,true},{7,7},{6,8},{5,1,true},{4,2}},
               "An exhausted strip pool must continue the newest strip before eviction");
        stream.reset();
        expect(stream, {}, "Seek retained old columns");
    }
}

void capacity() {
    SnowStream stream(settings());
    for (int i = 1; i <= 6; ++i) emit(stream, i);
    const DustSource stopped{{},{0,0,0},{1,0,0},{0,0,1},{0,1,0},1,1,false};
    stream.step(false, &stopped);
    expect(stream, {{6,2,true},{5,3},{4,4},{3,5}}, "Rejection must still evict two oldest columns");
    stream.step(false, nullptr);
    emit(stream, 8);
    emit(stream, 9);
    emit(stream, 10);
    expect(stream, {{10,0,true},{9,1},{8,2},{6,2,true},{5,3}},
           "Rejected launch must advance the phase and break; four old columns must shrink to two");

    stream.reset();
    for (int i = 1; i <= 7; ++i) emit(stream, i, i == 3);
    expect(stream, {{7,7,true},{6,8},{5,9},{4,10}}, "Eviction must drop a three-column strip in full");
}

void expiry() {
    auto config = settings();
    config.top_fade = 25;
    config.bottom_fade = 50;
    SnowStream stream(config);
    emit(stream, 1);
    emit(stream, 2);
    emit(stream, 3);
    stream.step(false, nullptr);
    expect(stream, {{3,5,true},{2,6},{1,7,false,true}}, "A live top or the first dead endpoint was pruned");
    stream.step(false, nullptr);
    expect(stream, {{3,5,true},{2,6,false,true}}, "Only the newest transparent endpoint should remain");
    stream.step(false, nullptr);
    expect(stream, {}, "A fully transparent pair remained drawable");

    emit(stream, 4);
    for (int i = 0; i < 3; ++i) stream.step(false, nullptr);
    emit(stream, 5, true);
    expect(stream, {{5,3,true},{4,4,false,true}}, "A lone dead column must survive until a second endpoint");
    emit(stream, 6);
    emit(stream, 7);
    stream.step(false, nullptr);
    expect(stream, {{7,7,true},{6,8}}, "Expiring a previous strip damaged the newer one");
}
} // namespace

int main() try {
    breaks();
    capacity();
    expiry();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
