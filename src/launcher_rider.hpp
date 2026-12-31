#pragma once
#include <QImage>

namespace boarder {
class ArtPack;
class Installation;
class MenuModel;

struct LauncherRider {
    QImage rider, board;
};

QImage launcher_model_canvas(const ArtPack& pack);
QImage launcher_model_still(QImage& canvas, MenuModel&& model);
LauncherRider launcher_rider(const Installation& game, const ArtPack& pack);
} // namespace boarder
