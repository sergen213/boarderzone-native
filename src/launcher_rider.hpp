#pragma once
#include <QImage>

namespace boarder {
class Installation;
class MenuModel;

struct LauncherRider {
    QImage rider, board;
};

QImage launcher_model_still(QImage& canvas, MenuModel&& model);
LauncherRider launcher_rider(const Installation& game);
} // namespace boarder
