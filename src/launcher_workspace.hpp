#pragma once
#include "launcher_controls.hpp"
#include "launcher_home.hpp"
#include <QThreadPool>
#include <filesystem>

class QVBoxLayout;

namespace boarder {
class LauncherWorkspace final : public QWidget {
public:
    LauncherWorkspace();
    void set_art(const LauncherArt& art, bool european);
    QWidget* masthead();
    QWidget* welcome();

private:
    class Masthead;
    void paintEvent(QPaintEvent*) override;

    QImage ice_;
    LauncherRider equipment_;
    bool european_ = false;
    Masthead* masthead_;
    QWidget* welcome_ = nullptr;
};

class LauncherTool final {
public:
    explicit LauncherTool(QWidget* dialog);
    QVBoxLayout* layout();
    QTabWidget* tabs();
    void load(const std::filesystem::path& game_root);
    // The installation stays alive until the tool is destroyed.
    void load(const Installation& game);

private:
    void read_art(const Installation& game);
    void post_art(LauncherArt art, bool european);

    LauncherWorkspace* workspace_;
    QVBoxLayout* layout_;
    LauncherControls controls_;
    QObject art_context_;
    // Destruction joins workers before the queued delivery context is destroyed.
    QThreadPool art_worker_;
};

QString launcher_stylesheet();
} // namespace boarder
