// Resources by 1-based handle; freed slots are reused.
#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace hr::render::vk {

template <class T>
class Pool {
public:
    std::uint32_t add(T&& v)
    {
        if (!free_.empty()) {
            const std::uint32_t i = free_.back();
            free_.pop_back();
            items_[i] = std::move(v);
            return i + 1;
        }
        items_.emplace_back(std::move(v));
        return std::uint32_t(items_.size());
    }
    T* get(std::uint32_t h) { return h && h <= items_.size() && items_[h - 1] ? &*items_[h - 1] : nullptr; }
    void remove(std::uint32_t h)
    {
        items_[h - 1].reset();
        free_.push_back(h - 1);
    }
    template <class F> void forEach(F&& f)
    {
        for (auto& i : items_)
            if (i)
                f(*i);
    }
    void clear()
    {
        items_.clear();
        free_.clear();
    }

private:
    std::vector<std::optional<T>> items_;
    std::vector<std::uint32_t> free_;
};

} // namespace hr::render::vk
