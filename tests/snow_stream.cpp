#include "snow_stream.hpp"
#include <array>
#include <cmath>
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
void launch(SnowStream& stream, float z, bool airborne = false) {
    const DustSource source{{0,0,z},{0,0,16},{1,0,0},{0,0,1},{0,1,0},1,1,false};
    stream.begin_dispatch(airborne);
    stream.launch(source);
}

void emit(SnowStream& stream, float z, bool airborne = false) {
    launch(stream, z, airborne);
    stream.present(.01f);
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
    stream.begin_dispatch(false);
    stream.launch(stopped);
    stream.present(.01f);
    expect(stream, {{6,2,true},{5,3},{4,4},{3,5}}, "Rejection must still evict two oldest columns");
    stream.begin_dispatch(false);
    stream.present(.01f);
    emit(stream, 8);
    emit(stream, 9);
    emit(stream, 10);
    expect(stream, {{10,0,true},{9,1},{8,2},{6,2,true},{5,3}},
           "Rejected launch must advance the phase and break; four old columns must shrink to two");

    stream.reset();
    for (int i = 1; i <= 7; ++i) emit(stream, i, i == 3);
    expect(stream, {{7,7,true},{6,8},{5,9},{4,10}}, "Eviction must drop a three-column strip in full");
}

void shadow_grid() {
    std::array<StreamPoint, 9> points{};
    points.front().position = {2, 100, -1};
    points.back().position = {93, -50, 81};
    const auto height = [](double x, double z) { return x * x + z; };
    for (unsigned rows = 1; rows <= 8; ++rows) {
        const unsigned cells = rows < 6 ? 0 : rows == 8 ? 4 : 3;
        const glm::vec3 projected{2.f + 2 * cells, -999, -1.f + cells};
        unsigned written = 0;
        emit_stream_shadow(std::span(points).first(rows + 1), {.25f, 1}, projected, .5f, .25f, height,
                           [&](unsigned row, glm::vec3 p, float shade) {
            require(row == written++ && row <= cells, "Shadow column order or extent");
            require(p == glm::vec3(2.f + 2 * row, 2.75f + 21 * row, -1.f + row),
                    "Shadow must lift the terrain and extrapolate the first three cells");
            require(shade == (row == cells ? 0.f : .125f + .375f * row / cells),
                    "Shadow gradient must start at the bottom and end black");
        });
        require(written == (cells ? cells + 1 : 0), "Wrong shadow density or unsupported short column");
    }
}

void shadow_strip_budget() {
    auto config = settings();
    config.max_columns = 10;
    config.rows = 6;
    SnowStream stream(config);
    for (unsigned i = 1; i <= 8; ++i) emit(stream, float(i), i == 2 || i == 5 || i == 7);

    // Newest first: a singleton, then strips of two, three and two.
    // The second pair would fit if the oversized middle strip were skipped.
    unsigned remaining = 16;
    unsigned columns = 0;
    stream.visit_strips([&](unsigned count) {
        const unsigned vertices = count * (stream_shadow_rows(config.rows) + 1);
        if (vertices > remaining) return false;
        remaining -= vertices;
        return true;
    }, [&](bool first, unsigned, const StreamOpacity&, std::span<const StreamPoint> points) {
        require(first == (columns == 0) && points.front().position.z == 7.f - columns,
                "Shadow joined separate strips or included the newest singleton");
        ++columns;
    });
    require(columns == 2 && remaining == 8, "Shadow overflow truncated a strip or let an older strip through");

    unsigned visible = 0;
    stream.visit([&](bool first, unsigned, const StreamOpacity&, std::span<const StreamPoint> points) {
        require(first == (visible == 0 || visible == 2 || visible == 5) && points.front().position.z == 7.f - visible,
                "Limited shadow traversal changed ribbon order or strip breaks");
        ++visible;
    });
    require(visible == 7, "Shadow budget clipped the ribbon");
}

void shadow_lights() {
    const glm::vec3 sun{0,-1,0};
    StreamShadowLight light({3,4,5});
    require(light.direction(sun, 0) == sun, "Empty lamp cell lost the sun direction");
    light.consider({3,4,7}, 7);
    light.consider({7,4,5}, 28);
    const auto mixed = light.direction(sun, 2);
    require(glm::distance(mixed, glm::vec3(0,-2,1) / std::sqrt(5.f)) < 1e-5f,
            "Equal inverse-square scores must keep the first lamp and mix with weighted sun");
    light.consider({4,4,5}, 3.5f);
    require(glm::distance(light.direction(sun, 2), glm::vec3(1,-1,0) / std::sqrt(2.f)) < 1e-5f,
            "The closest stronger contribution did not replace the previous shadow direction");

    // The score uses .25, but rounding X² first puts the normalization
    // input one float above .25. The opposing sun then wins by one ulp
    // on both axes instead of cancelling the lamp exactly.
    StreamShadowLight opposed({0,0,0});
    opposed.consider({.4f,.3f,0}, .25f);
    const auto residual = opposed.direction({-.8f,-.6f,0}, 4.f / 7);
    require(glm::distance(residual, glm::vec3(-1,-1,0) / std::sqrt(2.f)) < 1e-5f,
            "Opposing lamp and sun lost the residual shadow direction");
}

void batched_presentation() {
    SnowStream stream(settings());
    launch(stream, 1);
    launch(stream, 2);
    stream.visit([](bool, unsigned, StreamOpacity opacity, std::span<const StreamPoint> points) {
        require(points.front().position.x == 0 && opacity.bottom == 1,
                "A dispatch aged the snow ribbon before paint");
    });
    stream.break_strip();
    stream.present(.03f);
    expect(stream, {{2,6,true},{1,7}}, "A hidden paint consumed the requested strip break");
    stream.visit([](bool, unsigned, StreamOpacity opacity, std::span<const StreamPoint> points) {
        require(std::abs(points.front().position.x - .09f) < 1e-6f &&
                std::abs(opacity.bottom - .9805f) < 1e-6f,
                "All ribbon columns, including births, must age by the same paint interval");
    });
    emit(stream, 3);
    emit(stream, 4);
    expect(stream, {{4,0,true},{3,1},{2,6,true},{1,7}}, "Paint lost the pending break");
}

void expiry() {
    auto config = settings();
    config.top_fade = 25;
    config.bottom_fade = 50;
    SnowStream stream(config);
    emit(stream, 1);
    emit(stream, 2);
    emit(stream, 3);
    stream.present(.01f);
    // Four fades of 25 at the native .01f tick leave a positive top
    // remainder. Rounding the decrement first would end the strip early.
    stream.visit([](bool, unsigned phase, const StreamOpacity& opacity, std::span<const StreamPoint>) {
        if (phase == 7)
            require(opacity.bottom == 0 && opacity.top == 0x1.8p-28f, "The last live top was rounded away");
    });
    expect(stream, {{3,5,true},{2,6},{1,7}}, "A live top was treated as a transparent endpoint");
    stream.present(.01f);
    expect(stream, {{3,5,true},{2,6},{1,7,false,true}}, "The first transparent endpoint was pruned early");
    stream.present(.01f);
    expect(stream, {{3,5,true},{2,6,false,true}}, "Only the newest transparent endpoint should remain");
    stream.present(.01f);
    expect(stream, {}, "A fully transparent pair remained drawable");

    emit(stream, 4);
    for (int i = 0; i < 3; ++i) stream.present(.01f);
    emit(stream, 5, true);
    expect(stream, {{5,3,true},{4,4,false,true}}, "A lone dead column must survive until a second endpoint");
    emit(stream, 6);
    emit(stream, 7);
    stream.present(.01f);
    expect(stream, {{7,7,true},{6,8},{5,3,true},{4,4,false,true}}, "A live top lost its strip");
    stream.present(.01f);
    expect(stream, {{7,7,true},{6,8}}, "Expiring a previous strip damaged the newer one");
}

void hidden_expiry() {
    auto config = settings();
    config.top_fade = config.bottom_fade = 25;
    SnowStream stream(config);
    emit(stream, 1);
    emit(stream, 2);
    expect(stream, {{2,6,true},{1,7}}, "The original pair must still be visible before hiding");
    stream.break_strip();
    for (int i = 0; i < 5; ++i) stream.present(.01f);
    expect(stream, {}, "Existing columns must expire while the rider is hidden");
    emit(stream, 3);
    emit(stream, 4);
    expect(stream, {{4,4,true},{3,5}}, "A hidden tick split the strip before it expired and reseeded its UV phase");
}
} // namespace

int main() try {
    breaks();
    capacity();
    batched_presentation();
    expiry();
    hidden_expiry();
    shadow_grid();
    shadow_strip_budget();
    shadow_lights();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
