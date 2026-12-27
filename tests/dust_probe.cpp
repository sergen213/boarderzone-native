#include "dust_probe.hpp"
#include "ride_surface.hpp"
#include "trajectory.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace boarder;

void check(bool condition, const char* reason) {
    if (!condition) throw std::logic_error(reason);
}

bool close(float a, float b) { return std::abs(a - b) < 1e-5f; }
bool close(glm::vec3 a, glm::vec3 b) { return close(a.x, b.x) && close(a.y, b.y) && close(a.z, b.z); }

constexpr glm::vec3 origin{4, -.7f, 4};
constexpr glm::vec2 extent{.2f, .8f};
constexpr TrackPoint body{4, -1, 4};

DustSource probe(const HeightField& grid, glm::vec3 position, glm::vec3 velocity, const glm::mat3& orientation) {
    return dust_probe(grid, position, velocity, orientation, extent, board_slip(grid, body, velocity, orientation[2]));
}

void straight(const HeightField& flat) {
    const glm::mat3 identity(1.f);
    const auto forward = probe(flat, origin, {0, 0, 12}, identity);
    check(close(forward.velocity, {0, 0, 12}) && close(forward.direction, {0, 0, 1}), "world velocity and board Z");
    check(!forward.reverse && close(forward.cant, 0) && close(forward.side, {-1, 0, 0}), "straight travel side");
    check(close(forward.position, {4.2f, 0, 4}) && close(forward.normal, {0, -1, 0}), "flat edge midpoint");
    const auto backward = probe(flat, origin, {0, 0, -12}, identity);
    check(backward.reverse && close(backward.direction, forward.direction), "reverse keeps board axis");
    check(close(backward.position, forward.position), "reverse midpoint");
    const auto stationary = probe(flat, origin, {}, identity);
    check(!stationary.reverse && close(stationary.position, forward.position), "stationary probe");
    const auto vertical = board_slip(flat, body, {0, 4, 0}, identity[2]);
    check(vertical.forward == 1 && vertical.lateral == 0, "Vertical travel has no transverse slip");
    const auto cutoff = board_slip(flat, body, {0x1p-12f, 0, 0x1p-12f}, identity[2]);
    check(close(cutoff.forward, .70710678f) && close(cutoff.lateral, .70710678f),
          "An exact epsilon-length square still defines the slip plane");
}

void tilted(const HeightField& flat) {
    const glm::mat3 pitch({1, 0, 0}, {0, .8f, -.6f}, {0, .6f, .8f});
    const auto forward = probe(flat, origin, {3, 0, 3}, pitch);
    check(!forward.reverse && close(forward.cant, .5f), "pitch removed from slip angle");
    check(close(forward.position, {4.2f, 0, 3.68f}) && close(forward.side, {1, 0, 0}), "positive cant edge");
    const auto reverse = probe(flat, origin, {-3, 0, -3}, pitch);
    check(reverse.reverse && close(reverse.cant, -.5f), "signed reverse angle");
    check(close(reverse.position, {3.8f, 0, 4.32f}) && close(reverse.side, {-1, 0, 0}), "opposite edge and end");
    const auto broadside = probe(flat, origin, {-3, 0, 0}, pitch);
    check(close(board_slip(flat, body, {-3,0,0}, pitch[2]).lateral, -1), "Broadside lateral projection");
    check(!broadside.reverse && close(broadside.cant, -1) && close(broadside.position, {4.2f, 0, 3.36f}),
          "zero longitudinal projection keeps the first edge");
}

void edge_boundaries(const HeightField& flat) {
    const glm::mat3 identity(1.f);
    // A tiny negative forward projection vanishes when the cosine spills,
    // but the live sign still chooses the reverse end of the negative edge.
    const auto reverse = dust_probe(flat, origin, {}, identity, extent, {-0x1p-151, -1});
    check(reverse.reverse && close(reverse.position, {3.8f, 0, 4.8f}),
          "Rounding the forward sign selected the broadside corner");

    // Rounding the cosine to one removes all cant before choosing a side.
    const auto aligned = dust_probe(flat, origin, {}, identity, extent, {1.0 - 0x1p-26, .0001});
    check(aligned.cant == 0 && aligned.side.x < 0 && aligned.position.z == origin.z,
          "An unrounded cosine moved the probe off the edge midpoint");

    const glm::mat3 vertical({1,0,0}, {0,0,-1}, {0,1,0});
    const auto parallel = dust_probe(flat, origin, {}, vertical, extent, {1, 0});
    check(parallel.side == glm::vec3(1,0,0), "Parallel board and normal must fall back to world X");
}

void slope() {
    HeightField grid{12, 8, 1, {}};
    for (unsigned row = 0; row < grid.rows; ++row)
        for (unsigned col = 0; col < grid.columns; ++col)
            grid.heights.push_back(col < 5 ? 0.f : float(col - 5));
    const glm::mat3 rolled({.8f, .6f, 0}, {-.6f, .8f, 0}, {0, 0, 1});
    const auto source = probe(grid, {8, 1, 4}, {1, -2, 1}, rolled);
    // The body sits over a flat patch: projected Z has components 1/sqrt(6)
    // along travel and 1/sqrt(2) across it, hence a 60-degree slip.
    check(close(source.cant, 2.f / 3), "travel and lateral plane sampled under body");
    check(close(source.position, {8.16f, 2.16f, 4 - .8f * 2 / 3}), "rolled edge projected onto slope");
    check(close(source.normal, {.7071068f, -.7071068f, 0}) && close(source.side, {.7071068f, .7071068f, 0}),
          "launch frame sampled under the edge");
}
} // namespace

int main() try {
    const boarder::HeightField flat{8, 8, 1, std::vector<float>(64, 0)};
    straight(flat);
    tilted(flat);
    edge_boundaries(flat);
    slope();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
