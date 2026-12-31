#include "launcher_rider.hpp"
#include "config.hpp"
#include "menu_data.hpp"
#include "menu_model.hpp"

#include <QPainter>
#include <QRect>
#include <algorithm>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace boarder {
namespace {
MenuSelectionControl preview_control(const Installation& game, const MenuStrings& strings,
                                     std::string_view page_id, std::string_view kind) {
    auto page = menu_selection_page(game, strings, page_id);
    const auto control = std::ranges::find(page.controls, kind, &MenuSelectionControl::kind);
    if (control == page.controls.end())
        throw std::runtime_error("Missing " + std::string(kind) + " in " + std::string(page_id));
    return std::move(*control);
}
} // namespace

QImage launcher_model_canvas(const ArtPack& pack) {
    const int scale = pack.empty() ? 1 : 2;
    QImage canvas(1024 * scale, 768 * scale, QImage::Format_ARGB32_Premultiplied);
    canvas.setDevicePixelRatio(scale);
    return canvas;
}

QImage launcher_model_still(QImage& canvas, MenuModel&& model) {
    canvas.fill(Qt::transparent);
    {
        QPainter painter(&canvas);
        // The selector's reduced-motion pose shows the rider's front and the top of the board.
        model.draw(painter, 0, true);
    }

    QRect bounds;
    for (int y = 0; y < canvas.height(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(canvas.constScanLine(y));
        int left = 0;
        while (left < canvas.width() && !qAlpha(row[left])) ++left;
        if (left == canvas.width()) continue;
        int right = canvas.width() - 1;
        while (right > left && !qAlpha(row[right])) --right;
        bounds = bounds.united(QRect(left, y, right - left + 1, 1));
    }

    if (bounds.isEmpty()) throw std::runtime_error("Empty launcher model preview");
    auto cropped = canvas.copy(bounds);
    if (cropped.isNull()) throw std::runtime_error("Cannot allocate launcher model crop");
    return cropped;
}

LauncherRider launcher_rider(const Installation& game, const ArtPack& pack) {
    const auto strings = menu_strings(game);
    auto canvas = launcher_model_canvas(pack);
    if (canvas.isNull()) throw std::runtime_error("Cannot allocate launcher model canvas");

    return {
        launcher_model_still(canvas, MenuModel(game,
            preview_control(game, strings, "ID_ARCADE_CHOOSE_CHARACTER", "Character_Shower"),
            "data/characters/akiko/plrcnf.txt", pack)),
        launcher_model_still(canvas, MenuModel(game,
            preview_control(game, strings, "ID_ARCADE_CHOOSE_BOARD", "Board_Shower"),
            read_settings(game.require("data/boards/board_8/menu_board_cnf.txt")), pack)),
    };
}
} // namespace boarder
