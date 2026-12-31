#include "launcher_sections.hpp"
#include "installation.hpp"
#include "launcher_home.hpp"
#include "menu_art.hpp"
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace boarder {
namespace {
constexpr QColor gold(255, 193, 42);
constexpr QColor ice_text(192, 217, 241);
constexpr QColor navy(10, 25, 45, 239);
constexpr std::array light_names{"Day", "Sunset", "Cloudy", "Night"};

QImage optional_texture(const Installation& game, const std::string& key, const ArtPack& pack) {
    try {
        return menu_texture(game, key, 256, pack);
    } catch (const std::runtime_error&) {
        // Presentation is optional on incomplete or modified installations.
        return {};
    }
}

void cover(QPainter& painter, const QRectF& target, const QImage& image, QRectF source = {}) {
    if (image.isNull() || target.isEmpty()) return;
    if (source.isEmpty()) source = QRectF(image.rect());
    QRectF crop(QPointF(), target.size().scaled(source.size(), Qt::KeepAspectRatio));
    crop.moveCenter(source.center());
    painter.drawImage(target, image, crop);
}

QPainterPath angled_plate(const QRectF& area, qreal cut) {
    QPainterPath path;
    path.moveTo(area.left() + cut, area.top());
    path.lineTo(area.topRight());
    path.lineTo(area.bottomRight());
    path.lineTo(area.bottomLeft());
    path.closeSubpath();
    return path;
}

void text(QPainter& painter, const QRectF& area, const QString& words, int size, QColor ink,
          bool heading = false) {
    if (area.isEmpty() || words.isEmpty()) return;
    QFont type = painter.font();
    type.setPixelSize(size);
    type.setWeight(heading ? QFont::Black : QFont::DemiBold);
    type.setItalic(heading);
    painter.setFont(type);
    const auto printed = QFontMetrics(type).elidedText(words, Qt::ElideRight, int(area.width()) - 2);
    if (heading) {
        painter.setPen(QColor(2, 10, 22, 220));
        painter.drawText(area.translated(1, 2), Qt::AlignVCenter, printed);
    }
    painter.setPen(ink);
    painter.drawText(area, Qt::AlignVCenter, printed);
}

QString display_part(QString value) {
    value.replace('_', ' ').replace('-', ' ');
    if (!value.isEmpty()) value[0] = value.at(0).toUpper();
    return value;
}

struct Design {
    enum Kind { Tracks, Resources, Missing, Graphics, Records } kind;
    const char* name;
    const char* heading;
    const char* subtitle;
    int height;
};
constexpr std::array designs{
    Design{Design::Tracks, "Tracks", "COURSE SELECT", "Choose a course", 49},
    Design{Design::Resources, "Resources", "RESOURCE INDEX", "Search installed game assets", 42},
    Design{Design::Missing, "Missing", "MISSING DATA", "Files reported by the installation check", 39},
    Design{Design::Graphics, "3D settings", "3D SETTINGS", "Display and rendering", 43},
    Design{Design::Records, "Records", "HALL OF FAME", "Course standings", 70},
};
} // namespace

LauncherSectionArt load_section_art(const Installation& game, const ArtPack& pack) {
    LauncherSectionArt art;
    constexpr char level_root[] = "data/levels/";
    constexpr std::string_view plate_leaf = "menu_texture_normal.tga";
    for (auto entry = game.files().lower_bound(level_root);
         entry != game.files().end() && entry->first.starts_with(level_root); ++entry) {
        const auto& key = entry->first;
        if (!key.ends_with("/menu_texture_normal.tga")) continue;
        auto image = optional_texture(game, key, pack);
        if (!image.isNull())
            art.courses.insert(QString::fromUtf8(key.data(), key.size() - plate_leaf.size()), std::move(image));
    }
    constexpr std::array light_keys{"data/main_menu/day2.tga", "data/main_menu/sunset2.tga",
                                    "data/main_menu/cloudy2.tga", "data/main_menu/night2.tga"};
    for (std::size_t i = 0; i != art.lighting.size(); ++i)
        art.lighting[i] = optional_texture(game, light_keys[i], pack);
    art.housemarque = optional_texture(game, "data/main_menu/hmg_logo_selected.tga", pack);
    art.ink = optional_texture(game, "data/main_menu/inksplash.tga", pack);
    art.warning_stripe = optional_texture(game, "data/main_menu/warning_stripe.tga", pack);
    return art;
}

class LauncherSections::Rail final : public QWidget {
public:
    Rail(const Design& design, QWidget* parent) : QWidget(parent), design_(design) {
        setFixedHeight(design_.height);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setAccessibleName(QString::fromLatin1(design_.heading));
        setAccessibleDescription(QString::fromLatin1(design_.subtitle));
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

    void set_art(const LauncherSectionArt& art) {
        art_ = art;
        update();
    }

    void set_course(const QString& directory, const QString& caption) {
        if (design_.kind != Design::Tracks && design_.kind != Design::Records) return;
        directory_ = directory;
        caption_ = caption;
        setAccessibleDescription(caption.isEmpty() ? QString::fromLatin1(design_.subtitle) : caption);
        update();
    }

private:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        switch (design_.kind) {
        case Design::Tracks: course(painter, false); break;
        case Design::Resources: resources(painter); break;
        case Design::Missing: missing(painter); break;
        case Design::Graphics: graphics(painter); break;
        case Design::Records: course(painter, true); break;
        }
    }

    void labels(QPainter& painter, qreal left, qreal right, QColor accent) const {
        const qreal center = height() / 2.0;
        text(painter, {left, center - 19, right - left, 22}, QString::fromLatin1(design_.heading), 17,
             Qt::white, true);
        text(painter, {left, center + 2, right - left, 15},
             caption_.isEmpty() ? QString::fromLatin1(design_.subtitle) : caption_, 11, accent);
    }

    void course(QPainter& painter, bool records) const {
        const qreal w = width(), h = height();
        const auto found = art_.courses.constFind(directory_);
        const QImage* photo = found == art_.courses.cend() ? nullptr : &*found;
        const qreal scenery = std::min(w * .51, (records ? 3.4 : 4.0) * h);
        const QRectF slope(w - scenery, 0, scenery, h);
        const auto mask = angled_plate(slope, .33 * h);
        painter.fillRect(rect(), navy);
        if (photo || (records && !art_.ice.isNull())) {
            painter.save();
            painter.setClipPath(mask);
            if (photo) cover(painter, slope, *photo);
            else cover(painter, slope, art_.ice, launcher_snow(art_.ice));
            QLinearGradient shade(slope.topLeft(), slope.bottomLeft());
            shade.setColorAt(0, QColor(12, 36, 64, 15));
            shade.setColorAt(1, QColor(9, 28, 53, 92));
            painter.fillRect(slope, shade);
            painter.restore();
            painter.setPen(QPen(gold, 2));
            painter.drawLine(slope.bottomLeft(), slope.topLeft() + QPointF(.33 * h, 0));
        }
        painter.fillRect(QRectF(0, h - 1, w, 1), gold);
        labels(painter, 13, photo || (records && !art_.ice.isNull()) ? slope.left() : w - 7, gold);
    }

    void resources(QPainter& painter) const {
        const qreal w = width(), h = height();
        QLinearGradient plate(0, 0, w, 0);
        plate.setColorAt(0, navy);
        plate.setColorAt(.60, QColor(10, 25, 45, 224));
        plate.setColorAt(1, QColor(22, 58, 94, 178));
        painter.fillRect(rect(), plate);
        if (!art_.ink.isNull()) {
            const QRectF image(w * .58, 0, w * .42, h);
            const auto scale = art_.ink.devicePixelRatio();
            cover(painter, image, art_.ink, {24 * scale, 110 * scale, 232 * scale, 103 * scale});
        }
        const bool emblem = !art_.housemarque.isNull();
        if (emblem) painter.drawImage(QRectF(5, 2, h - 4, h - 4), art_.housemarque);
        const qreal left = emblem ? h + 8 : 12;
        painter.fillRect(QRectF(left, h - 1, std::min<qreal>(156, w - left), 1), gold);
        labels(painter, left, std::max(left, w * .65), ice_text);
    }

    void missing(QPainter& painter) const {
        const qreal w = width(), h = height();
        painter.fillRect(rect(), QColor(28, 29, 39, 233));
        painter.fillRect(QRectF(0, 0, w, 1), gold);
        const bool stripe = !art_.warning_stripe.isNull();
        if (stripe) {
            painter.save();
            const QRectF hazard(w - 72, 0, 72, h);
            painter.setClipPath(angled_plate(hazard, 20));
            for (qreal x = hazard.left(); x < w; x += h)
                painter.drawImage(QRectF(x, 0, h, h), art_.warning_stripe);
            painter.restore();
        }
        labels(painter, 13, w - (stripe ? 76 : 7), gold);
    }

    void graphics(QPainter& painter) const {
        const qreal w = width(), h = height();
        painter.fillRect(rect(), navy);
        const bool art_present = std::ranges::any_of(art_.lighting, [](const auto& image) { return !image.isNull(); });
        const qreal cell = std::min<qreal>(109, (w - 166) / art_.lighting.size());
        const bool show_lights = art_present && cell >= 37;
        const qreal first = show_lights ? w - cell * art_.lighting.size() : w;
        painter.fillRect(QRectF(0, h - 1, first, 1), gold);
        labels(painter, 13, first - 5, ice_text);
        if (!show_lights) return;
        for (std::size_t i = 0; i != art_.lighting.size(); ++i) {
            const qreal x = first + i * cell;
            painter.fillRect(QRectF(x, 1, cell - 1, h - 1), QColor(35, 60, 91, 214));
            const auto& light = art_.lighting[i];
            const bool have_icon = !light.isNull();
            const qreal icon = h - 11;
            if (have_icon) painter.drawImage(QRectF(x + (cell < 76 ? (cell - icon) / 2 : 5), 5, icon, icon), light);
            if (!have_icon || cell >= 76) {
                const qreal left = x + (have_icon ? icon + 9 : 5);
                text(painter, {left, 0, x + cell - left - 3, h}, QString::fromLatin1(light_names[i]), 11, ice_text);
            }
        }
    }

    const Design& design_;
    LauncherSectionArt art_;
    QString directory_, caption_;
};

void LauncherSections::set_art(const LauncherSectionArt& art) {
    art_ = art;
    for (const auto& rail : rails_)
        if (rail) rail->set_art(art_);
}

QWidget* LauncherSections::panel(QWidget* content, const QString& name) {
    const auto design = std::ranges::find_if(designs, [&](const Design& choice) {
        return name == QLatin1StringView(choice.name);
    });
    if (design == designs.end()) return content;
    std::erase_if(rails_, [](const auto& rail) { return rail.isNull(); });

    auto* host = new QWidget;
    auto* layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto* rail = new Rail(*design, host);
    rail->set_art(art_);
    rail->set_course(course_directory_, course_caption_);
    layout->addWidget(rail);
    layout->addWidget(content, 1);
    rails_.emplace_back(rail);
    return host;
}

void LauncherSections::set_course(const QString& config) {
    const auto directory = config.isEmpty() ? QString{} :
        QString::fromStdString(course_content_directory(config.toStdString()));
    const auto venue = display_part(config.section('/', 2, 2));
    const auto route = display_part(config.section('/', -2, -2));
    const auto caption = venue.isEmpty() || route.isEmpty() ? route : venue + " / " + route;
    if (course_directory_ == directory && course_caption_ == caption) return;
    course_directory_ = directory;
    course_caption_ = caption;
    for (const auto& rail : rails_)
        if (rail) rail->set_course(course_directory_, course_caption_);
}
} // namespace boarder
