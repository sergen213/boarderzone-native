#pragma once

#include <QHash>
#include <QImage>
#include <QPointer>
#include <QString>
#include <array>
#include <vector>

class QWidget;

namespace boarder {
class Installation;

struct LauncherSectionArt {
    QHash<QString, QImage> courses;
    std::array<QImage, 4> lighting;
    QImage housemarque, ink, warning_stripe, ice;
};

LauncherSectionArt load_section_art(const Installation& game);

class LauncherSections {
public:
    void set_art(const LauncherSectionArt& art);
    QWidget* panel(QWidget* content, const QString& name);
    void set_course(const QString& config);

private:
    class Rail;
    LauncherSectionArt art_;
    QString course_directory_, course_caption_;
    std::vector<QPointer<Rail>> rails_;
};
} // namespace boarder
