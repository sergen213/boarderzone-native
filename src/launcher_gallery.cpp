#include "launcher_gallery.hpp"
#include "arcade.hpp"
#include "installation.hpp"
#include "launcher_rider.hpp"
#include "menu_art.hpp"
#include "menu_model.hpp"
#include "roster_items.hpp"

#include <QFontMetrics>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QListWidget>
#include <QPainter>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <ranges>
#include <stdexcept>

namespace boarder {
namespace {
constexpr int rating_max = 5;
constexpr std::array rating_fields{"Sidecut_Radius", "Friction", "Flexibility"};
constexpr std::array rating_labels{"Turning", "Speed", "Flexibility"};
const QColor gold(255, 190, 23);

void optional_art(auto load) {
    // An incomplete optional preview must not invalidate inspection or hide another item.
    try { load(); }
    catch (const std::runtime_error&) {}
    catch (const std::out_of_range&) {} // A malformed mesh can refer outside a binding table.
}

const MenuSelectionControl* control(const MenuSelectionPage& page, std::string_view kind) {
    const auto found = std::ranges::find(page.controls, kind, &MenuSelectionControl::kind);
    return found == page.controls.end() ? nullptr : &*found;
}

QString item_name(const QString& path) {
    auto name = path.section('/', -2, -2).replace('_', ' ');
    if (!name.isEmpty()) name[0] = name.front().toUpper();
    return name;
}

bool playable(const QString& path) {
    const auto id = path.section('/', -2, -2);
    return std::ranges::any_of(playable_riders, [&](auto rider) {
        return id.compare(QLatin1StringView(rider.data(), rider.size()), Qt::CaseInsensitive) == 0;
    });
}

void fit_image(QPainter& painter, const QRectF& box, const QImage& image) {
    const auto size = QSizeF(image.size()).scaled(box.size(), Qt::KeepAspectRatio);
    painter.drawImage(QRectF(box.center() - QPointF(size.width(), size.height()) * .5, size), image);
}

class Cutout final : public QWidget {
public:
    explicit Cutout(QWidget* parent) : QWidget(parent) {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setMinimumHeight(76);
    }

    void set_item(const LauncherGalleryArt::Item* item) {
        model_ = item ? item->model : QImage{};
        logo_ = item ? item->logo : QImage{};
        update();
    }

private:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        QRectF box = QRectF(rect()).adjusted(2, 2, -2, -2);
        if (!logo_.isNull()) {
            const QRectF badge(box.right() - 115, box.top(), 115, 51);
            fit_image(painter, badge, logo_);
            box.adjust(0, 0, model_.isNull() ? 0 : -58, 0);
        }
        if (!model_.isNull()) fit_image(painter, box.adjusted(4, 1, -4, -7), model_);
    }

    QImage model_, logo_;
};

class RatingStrip final : public QWidget {
public:
    explicit RatingStrip(QWidget* parent) : QWidget(parent) {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setMinimumWidth(64);
        setFixedHeight(16);
    }

    void set_images(const QImage& off, const QImage& on) {
        off_ = off;
        on_ = on;
        update();
    }

    void set_amount(int amount) {
        amount_ = amount;
        update();
    }

private:
    void paintEvent(QPaintEvent*) override {
        if (amount_ < 0 || off_.isNull() || on_.isNull()) return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const qreal step = std::min(width() / qreal(rating_max), 26.0);
        const auto left = (width() - step * rating_max) * .5;
        for (int i = 0; i < rating_max; ++i)
            fit_image(painter, QRectF(left + i * step, 0, step, height()), i < amount_ ? on_ : off_);
    }

    QImage off_, on_;
    int amount_ = -1;
};
} // namespace

LauncherGalleryArt load_gallery_art(const Installation& game, const Catalog& catalog, const ArtPack& pack) {
    LauncherGalleryArt art;
    MenuSelectionPage riders, boards;
    // Only the authored geometry and anchors matter here, not the menu language.
    optional_art([&] { riders = menu_selection_page(game, {}, "ID_ARCADE_CHOOSE_CHARACTER"); });
    optional_art([&] { boards = menu_selection_page(game, {}, "ID_ARCADE_CHOOSE_BOARD"); });
    const auto* rider = control(riders, "Character_Shower");
    const auto* deck = control(boards, "Board_Shower");
    const auto* logo = control(boards, "Board_Logo");
    auto canvas = launcher_model_canvas(pack);

    std::array<bool, playable_riders.size()> rendered{};
    for (const auto& key : catalog.characters) optional_art([&] {
        const auto id = roster_item_id(key);
        const auto found = std::ranges::find(playable_riders, id);
        if (found == playable_riders.end()) return;
        auto& item = art.riders[QString::fromStdString(key)];
        const auto name = character_display_name(game, *found);
        item.name = QString::fromLatin1(name.data(), name.size());
        auto& claimed = rendered[found - playable_riders.begin()];
        if (!claimed && rider && !canvas.isNull()) {
            claimed = true;
            item.model = launcher_model_still(canvas, MenuModel(game, *rider, key, pack));
        }
    });

    if (const auto* strip = control(boards, "Quality_Bar")) optional_art([&] {
        MenuSprites sprites;
        load_menu_sprites(sprites, game, strip->mesh);
        art.rating_off = sprites.at(strip->mesh).image;
        art.rating_on = sprites.at(strip->mesh + "_focus").image;
    });
    std::map<std::string, QImage> logos;
    // The supplied roster contains ten menu boards. Don't preload arbitrary mod rosters.
    for (const auto& key : catalog.boards | std::views::take(10)) optional_art([&] {
        auto [it, fresh] = art.boards.try_emplace(QString::fromStdString(key));
        if (!fresh) return;
        auto& item = it->second;
        const auto menu = key.substr(0, key.rfind('/') + 1) + "menu_board_cnf.txt";
        const auto settings = read_settings(game.require(menu));
        optional_art([&] {
            const auto name = text(settings, "name", "");
            item.name = QString::fromLatin1(name.data(), name.size());
        });
        for (std::size_t i = 0; i < rating_fields.size(); ++i) optional_art([&] {
            const auto* field = find_setting(settings, rating_fields[i]);
            if (!field) return;
            const auto value = number(*field);
            if (value >= 0 && value <= rating_max && value == std::trunc(value))
                item.ratings[i] = static_cast<int>(value);
        });
        if (logo) optional_art([&] {
            const auto texture = resource_key(text(settings, "logo_texture", ""));
            if (texture.empty()) return;
            auto [cached, uncached] = logos.try_emplace(texture);
            if (uncached) {
                MenuSprites sprites;
                load_menu_sprites(sprites, game, logo->mesh, texture, logo->mesh, pack);
                cached->second = sprites.at(logo->mesh).image;
            }
            item.logo = cached->second;
        });
        if (deck && !canvas.isNull())
            item.model = launcher_model_still(canvas, MenuModel(game, *deck, settings, pack));
    });
    return art;
}

class LauncherGallery::Preview final : public QWidget {
public:
    explicit Preview(bool boards) : boards_(boards) {
        setMinimumWidth(230);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(17, 16, 17, 14);
        layout->setSpacing(4);
        auto* caption = new QLabel(boards ? "DECK GALLERY" : "RIDER GALLERY", this);
        QFont caption_font = font();
        caption_font.setBold(true);
        caption_font.setLetterSpacing(QFont::AbsoluteSpacing, 1.4);
        caption->setFont(caption_font);
        caption->setStyleSheet("color: #ffbf24");
        layout->addWidget(caption);
        name_ = new QLabel(this);
        name_->setObjectName(boards ? "boardPreviewName" : "riderPreviewName");
        name_->setTextFormat(Qt::PlainText);
        name_->setWordWrap(true);
        QFont title = font();
        title.setPointSize(22);
        title.setWeight(QFont::Black);
        title.setItalic(true);
        name_->setFont(title);
        name_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        name_->setFixedHeight(2 * QFontMetrics(title).lineSpacing());
        name_->setStyleSheet("color: #ffffff");
        layout->addWidget(name_);
        art_ = new Cutout(this);
        layout->addWidget(art_, 1);
        if (boards_) {
            auto* grid = new QGridLayout;
            grid->setHorizontalSpacing(10);
            grid->setVerticalSpacing(2);
            for (int i = 0; i < int(rating_labels.size()); ++i) {
                auto* label = new QLabel(rating_labels[i], this);
                bars_[i] = new RatingStrip(this);
                values_[i] = new QLabel("—", this);
                values_[i]->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
                values_[i]->setMinimumWidth(QFontMetrics(font()).horizontalAdvance("5 / 5"));
                grid->addWidget(label, i, 0);
                grid->addWidget(bars_[i], i, 1);
                grid->addWidget(values_[i], i, 2);
            }
            grid->setColumnStretch(1, 1);
            layout->addLayout(grid);
        }
        status_ = new QLabel(this);
        status_->setObjectName(boards ? "boardPreviewStatus" : "riderPreviewStatus");
        status_->setTextFormat(Qt::PlainText);
        status_->setStyleSheet("color: #c9dff4");
        layout->addWidget(status_);
    }

    void set_ratings_art(const LauncherGalleryArt& art) {
        if (!boards_) return;
        for (auto* bar : bars_) bar->set_images(art.rating_off, art.rating_on);
    }

    void show_item(const QString& name, const QString& status, const LauncherGalleryArt::Item* item) {
        name_->setText(name);
        status_->setText(status);
        art_->set_item(item);
        if (!boards_) return;
        for (int i = 0; i < int(rating_labels.size()); ++i) {
            const auto value = item ? item->ratings[i] : -1;
            bars_[i]->set_amount(value);
            values_[i]->setText(value < 0 ? QString("—") : QString("%1 / %2").arg(value).arg(rating_max));
            values_[i]->setAccessibleName(QString::fromLatin1(rating_labels[i]) + ": " + values_[i]->text());
        }
    }

private:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        QLinearGradient ink(0, 0, width() * .8, height());
        ink.setColorAt(0, QColor(24, 56, 93, 240));
        ink.setColorAt(.5, QColor(9, 28, 55, 238));
        ink.setColorAt(1, QColor(5, 16, 33, 246));
        painter.fillRect(rect(), ink);
        painter.setPen(QColor(132, 177, 222, 120));
        painter.drawRect(rect().adjusted(0, 0, -1, -1));
        painter.setPen(Qt::NoPen);
        painter.setBrush(gold);
        const auto edge = width() * .48;
        painter.drawPolygon(QPolygonF{{0, 0}, {edge, 0}, {edge - 11, 4}, {0, 4}});
    }

    bool boards_;
    Cutout* art_;
    QLabel* name_;
    QLabel* status_;
    std::array<QLabel*, rating_labels.size()> values_{};
    std::array<RatingStrip*, rating_labels.size()> bars_{};
};

LauncherGallery::LauncherGallery(QListWidget* list, bool boards)
    : list_(list), preview_(new Preview(boards)), boards_(boards) {
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);
    layout->addWidget(list_, 4);
    layout->addWidget(preview_, 6);
    setFocusProxy(list_);
    connect(list_, &QListWidget::currentItemChanged, this, &LauncherGallery::select_item);
    select_item();
}

void LauncherGallery::set_art(const LauncherGalleryArt& art) {
    items_ = boards_ ? art.boards : art.riders;
    loading_ = false;
    preview_->set_ratings_art(art);
    for (int i = 0; i < list_->count(); ++i) {
        auto* row = list_->item(i);
        const auto path = row->data(Qt::UserRole).toString();
        if (path.isEmpty()) continue;
        const auto found = items_.find(path);
        const auto name = found == items_.end() || found->second.name.isEmpty() ? item_name(path) : found->second.name;
        row->setText(name);
        row->setToolTip(name + '\n' + path);
    }
    select_item();
}

void LauncherGallery::set_loading() {
    loading_ = true;
    select_item();
}

void LauncherGallery::select_item() {
    const auto* current = list_->currentItem();
    if (!current) {
        preview_->show_item(boards_ ? "Select a board" : "Select a character", "No selection", nullptr);
        return;
    }
    const auto path = current->data(Qt::UserRole).toString();
    const auto found = items_.find(path);
    const auto* item = found == items_.end() ? nullptr : &found->second;
    const auto name = item && !item->name.isEmpty() ? item->name : path.isEmpty() ? current->text() : item_name(path);
    const char* status = "Preview unavailable";
    if (!boards_ && !playable(path)) status = "Outfit only · No preview";
    else if (loading_) status = "Loading preview…";
    else if (item && !item->model.isNull()) status = boards_ ? "Original game deck" : "Original game model";
    preview_->show_item(name, QString::fromUtf8(status), item);
}
} // namespace boarder
