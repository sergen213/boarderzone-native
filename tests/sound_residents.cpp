#include "race_draw.hpp"
#include "sound_residents.hpp"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <iostream>
#include <stdexcept>

namespace {
using boarder::SoundResidents;

void expect(std::span<const std::size_t> selected, std::initializer_list<std::size_t> order,
            const char* reason) {
    if (!std::ranges::equal(selected, order)) throw std::logic_error(reason);
}

void same_leaf_refresh() {
    SoundResidents residents(4);
    const glm::vec3 body{-8, 0, -8};
    const glm::vec3 eye{-100, 0, -100};
    for (std::size_t slot = 0; slot < 4; ++slot) residents.refresh(slot, body);
    expect(residents.select(eye), {0, 1, 2, 3}, "Registration did not append in one leaf");

    residents.refresh(0, body);
    expect(residents.select(eye), {3, 1, 2, 0}, "An unchanged refresh did not swap the tail before reinserting");
    residents.refresh(1, {-7, 0, -8});
    expect(residents.select(eye), {3, 0, 2, 1}, "A move within the leaf lost its reinsert order");

    residents.remove(0);
    expect(residents.select(eye), {3, 1, 2}, "Unregistration shifted the remaining residents instead of swapping");
    residents.refresh(0, body);
    expect(residents.select(eye), {3, 1, 2, 0}, "A returning resident kept its old place in the leaf");
}

void spanning_leaves() {
    SoundResidents residents(3);
    // Radius two at the registration origin overlaps four leaves at the X/Z root splits.
    residents.refresh(0, {0, 0, 0});
    expect(residents.select({0, 0, 0}), {0}, "A spanning registration was returned more than once");
    residents.refresh(1, {-8, 0, -8});
    residents.refresh(2, {8, 0, 8});
    const glm::vec3 low{-100, 0, -100}, high{100, 0, 100};
    expect(residents.select(low), {0, 1}, "The rider was not registered on the low side of both splits");
    const auto selected = residents.select(high);
    expect(selected, {0, 2}, "The rider was not registered on the high side of both splits");

    residents.remove(0);
    expect(selected, {0, 2}, "Unregistering a rider modified the last selection before the next query");
    expect(residents.select(low), {1}, "Unregistration either left the old proxy or dropped its low-side neighbor");
    expect(residents.select(high), {2}, "Unregistration either left the old proxy or dropped its high-side neighbor");
}

void village_query_order() {
    SoundResidents residents(3);
    // First three Village Easy network starts from both editions, with the
    // recorded guide's starting height held constant for the three bodies.
    constexpr float height = -462.1337f;
    const glm::vec3 a{734.325f, height, 225.825f};
    const glm::vec3 b{732.656f, height, 225.498f};
    const glm::vec3 c{731.102f, height, 225.306f};
    for (std::size_t slot = 0; slot < 3; ++slot) residents.refresh(slot, {0, 0, 0});

    // First native lane visits at steps 1, 4 and 5; the observer looks before step 6.
    residents.refresh(0, a);
    residents.refresh(2, c);
    residents.refresh(1, b);
    const glm::vec3 west{636, -460, 324}; // The box touches x=736 and z=224.
    expect(residents.select(west), {0, 2, 1}, "The first scan did not see the leaf's lane refresh order");

    // Refreshes at steps 6, 9, 10 and 11 occur in the same leaves as before.
    residents.refresh(0, a);
    residents.refresh(2, c);
    residents.refresh(1, b);
    residents.refresh(0, a);
    expect(residents.select(west), {2, 1, 0}, "Same-leaf refreshes did not change the next scan's order");
    expect(residents.select({736, -460, 224}), {2, 1, 0}, "The covered subtree did not visit low X first");
    expect(residents.select({830, -460, 224}), {0, 2, 1}, "The clipped branch did not emit the east rider first");
}

void staggered_landing_order() {
    // Three US landing-scene riders occupy intersecting leaves. Lane 4 is
    // visible in the west leaf before the simultaneous pair in lanes 2 and 3.
    const std::array positions{
        glm::vec3{619.5681f, 374.706f, 2587.904f},
        glm::vec3{610.662f, 374.463f, 2584.447f},
        glm::vec3{609.559f, 374.476f, 2581.982f},
    };
    constexpr std::size_t first_lane = 2;
    boarder::SoundIndexPhases measured{2, 3, 0, 1, 1, 3}, legacy{};
    SoundResidents staggered(measured.size()), synchronized(legacy.size());
    for (std::size_t i = 0; i < positions.size(); ++i) {
        staggered.refresh(first_lane + i, {});
        synchronized.refresh(first_lane + i, {});
    }

    const auto moved = [&](SoundResidents& residents, boarder::SoundIndexPhases& phases) {
        for (auto i = positions.size(); i-- > 0;) {
            const auto lane = first_lane + i;
            if (boarder::refresh_due(phases[lane])) residents.refresh(lane, positions[i]);
        }
    };
    for (unsigned step = 0; step < 5; ++step) {
        moved(staggered, measured);
        moved(synchronized, legacy);
    }
    const glm::vec3 eye{616, 351, 2478};
    expect(staggered.select(eye), {4, 2, 3}, "Staggered phases did not give lane 2 the first contested line");
    expect(synchronized.select(eye), {4, 3, 2}, "Legacy phases did not give lane 3 the first contested line");

    // On the wraparound update, lane 2 did not leave the east leaf. Its
    // refresh still swaps lane 3 to the front and places lane 2 at the tail.
    moved(staggered, measured);
    expect(staggered.select({710, 351, 2478}), {3, 4, 2},
           "The next refresh did not swap the east leaf's tail into the first speaker slot");
}

void restart_clears_residents() {
    SoundResidents residents(2);
    const glm::vec3 old_body{734.325f, -462.1337f, 225.825f};
    residents.refresh(0, old_body);
    expect(residents.select(old_body), {0}, "The first round missed its rider");
    residents.clear();
    residents.refresh(1, {0, 0, 0});
    residents.refresh(0, {0, 0, 0});
    expect(residents.select(old_body), {}, "Restart retained the previous round's leaf residents");
    expect(residents.select({0, 0, 0}), {1, 0}, "Restart retained old selection stamps or order");
}
} // namespace

int main() try {
    same_leaf_refresh();
    spanning_leaves();
    village_query_order();
    staggered_landing_order();
    restart_clears_residents();
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
