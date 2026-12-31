#pragma once

#include "art_pack.hpp"
#include "world_config.hpp"
#include <memory>
#include <string_view>

class QPainter;

namespace boarder {
class Installation;
struct MenuSelectionControl;

class MenuModel {
public:
    MenuModel(const Installation& game, const MenuSelectionControl& control, std::string_view character,
              const ArtPack& pack = {});
    MenuModel(const Installation& game, const MenuSelectionControl& control, const Settings& board,
              const ArtPack& pack = {});
    ~MenuModel();
    void set_board(const Installation& game, const Settings& board);
    void draw(QPainter& painter, double seconds, bool reduce_motion);

private:
    struct Data;
    std::unique_ptr<Data> data_;
};
} // namespace boarder
