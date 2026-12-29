#pragma once

#include "launcher_button.hpp"

#include <QObject>
#include <QPointer>

class QTabWidget;

namespace boarder {

// Keep as a value next to the workspace pointer; this is not a QWidget child.
class LauncherControls final : public QObject {
public:
    explicit LauncherControls(QWidget* workspace);
    QTabWidget* tabs();
    void set_art(const LauncherButtons& art);

private:
    friend class LauncherTabBar;

    bool eventFilter(QObject* target, QEvent* event) override;
    bool owns(const QWidget& widget) const;

    QPointer<QWidget> workspace_;
    QPointer<QTabWidget> tabs_;
    LauncherButtons art_;
};

} // namespace boarder
