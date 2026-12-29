#pragma once

#include "sound_cells.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <span>
#include <tuple>
#include <vector>

namespace boarder {
inline bool refresh_due(auto& phase) {
    // G 100a1570 tests phase zero before advancing modulo five.
    const bool refresh = phase == 0;
    if (++phase == 5) phase = 0;
    return refresh;
}

// Only moving rider sounds: their radius-two boxes cannot cover a whole leaf.
// Each occupied leaf has its own order, even for riders in several leaves.
class SoundResidents {
public:
    explicit SoundResidents(std::size_t rider_count)
        : cells_(rider_count), links_(rider_count * cells_per_rider), seen_(rider_count) {
        leaves_.reserve(links_.size());
        visited_.reserve(links_.size());
        selected_.reserve(rider_count);
    }

    void clear() {
        for (auto& cells : cells_) cells.count = 0;
        leaves_.clear();
        visited_.clear();
        selected_.clear();
    }

    void refresh(std::size_t slot, glm::vec3 position) {
        // G 10005600: remove before appending, even if no cell changes.
        remove(slot);
        auto& cells = cells_[slot];
        cells = rider_sound_cells(position);
        for (unsigned i = 0; i < cells.count; ++i) {
            const auto id = cells.ids[i];
            const auto found = find_leaf(id);
            auto& leaf = found == leaves_.end() ? leaves_.emplace_back(Leaf{id}) : *found;
            const auto index = slot * cells_per_rider + i;
            connect(leaf, leaf.last, index);
            connect(leaf, index, none);
        }
    }

    void remove(std::size_t slot) {
        auto& cells = cells_[slot];
        for (unsigned i = 0; i < cells.count; ++i) {
            auto leaf = find_leaf(cells.ids[i]);
            const auto index = slot * cells_per_rider + i;
            const auto last = leaf->last;
            connect(*leaf, links_[last].previous, none);
            if (index != last) {
                // G 10006150 and 10005b00: the old tail takes the vacated slot.
                const auto [previous, next] = links_[index];
                connect(*leaf, previous, last);
                connect(*leaf, last, next);
            }
            if (leaf->first == none) {
                *leaf = leaves_.back();
                leaves_.pop_back();
            }
        }
        cells.count = 0;
    }

    // The returned range lives until the next select() or clear().
    std::span<const std::size_t> select(glm::vec3 eye) {
        visited_.clear();
        for (const auto& leaf : leaves_) {
            if (const auto order = sound_cell_order(leaf.id, eye))
                visited_.push_back({*order, leaf.first});
        }
        std::ranges::sort(visited_, {}, &VisitedLeaf::order);

        selected_.clear();
        std::ranges::fill(seen_, false);
        for (const auto& leaf : visited_) {
            for (auto index = leaf.first; index != none; index = links_[index].next) {
                const auto slot = index / cells_per_rider;
                if (seen_[slot]) continue;
                seen_[slot] = true;
                selected_.push_back(slot);
            }
        }
        return selected_;
    }

private:
    static constexpr auto none = std::numeric_limits<std::size_t>::max();
    static constexpr auto cells_per_rider = std::tuple_size_v<decltype(SoundCells::ids)>;

    struct Leaf {
        std::uint32_t id;
        std::size_t first = none, last = none;
    };
    struct Link {
        std::size_t previous, next;
    };
    struct VisitedLeaf {
        std::uint32_t order;
        std::size_t first;
    };

    std::vector<SoundCells> cells_;
    // A linked slot per potential membership avoids reserving a full field
    // of riders in every sparse leaf. The links stay put as leaves are pruned.
    std::vector<Link> links_;
    std::vector<Leaf> leaves_;
    std::vector<VisitedLeaf> visited_;
    std::vector<unsigned char> seen_;
    std::vector<std::size_t> selected_;

    std::vector<Leaf>::iterator find_leaf(std::uint32_t id) {
        return std::ranges::find(leaves_, id, &Leaf::id);
    }

    void connect(Leaf& leaf, std::size_t previous, std::size_t next) {
        (previous == none ? leaf.first : links_[previous].next) = next;
        (next == none ? leaf.last : links_[next].previous) = previous;
    }
};
} // namespace boarder
