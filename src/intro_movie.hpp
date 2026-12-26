#pragma once

#include <filesystem>
#include <memory>

class QPainter;
class QRect;

namespace boarder {
class Installation;
struct MenuPresentation;

// Empty when startup should go directly to the game menu.
std::filesystem::path opening_movie(const Installation& game, const MenuPresentation& menu);

class IntroMovie {
public:
    IntroMovie(const std::filesystem::path& movie, float volume);
    ~IntroMovie();
    enum class Step { waiting, changed, finished };
    Step advance();
    void draw(QPainter& painter, const QRect& bounds) const;
private:
    struct Playback;
    std::unique_ptr<Playback> playback_;
};
} // namespace boarder
