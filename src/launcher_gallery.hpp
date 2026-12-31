#pragma once

#include <QImage>
#include <QString>
#include <QWidget>
#include <array>
#include <map>

class QListWidget;

namespace boarder {
class ArtPack;
class Installation;
struct Catalog;

struct LauncherGalleryArt {
    struct Item {
        QString name;
        QImage model, logo;
        std::array<int, 3> ratings{-1, -1, -1}; // Turning, Speed, Flexibility; -1 means absent.
    };
    std::map<QString, Item> riders, boards;
    QImage rating_off, rating_on;
};

LauncherGalleryArt load_gallery_art(const Installation& game, const Catalog& catalog, const ArtPack& pack);

class LauncherGallery final : public QWidget {
public:
    LauncherGallery(QListWidget* list, bool boards);
    void set_art(const LauncherGalleryArt& art);
    void set_loading();

private:
    class Preview;
    void select_item();

    QListWidget* list_;
    Preview* preview_;
    bool boards_, loading_ = false;
    std::map<QString, LauncherGalleryArt::Item> items_;
};
} // namespace boarder
