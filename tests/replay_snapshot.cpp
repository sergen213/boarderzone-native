#include "replay_snapshot.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QImage>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
namespace fs = std::filesystem;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void write_file(const fs::path& path, const QByteArray& bytes) {
    QFile file(path);
    require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(bytes) == bytes.size() && file.flush(),
            "Could not create " + path.string());
}

void expect_save_error(const QImage& image, std::string_view detail) {
    try {
        boarder::save_replay_snapshot(image);
    } catch (const std::runtime_error& error) {
        require(std::string_view(error.what()).contains(detail), std::string("Unexpected snapshot error: ") + error.what());
        return;
    }
    throw std::runtime_error("Saving an invalid replay snapshot unexpectedly succeeded");
}

void check_pixels(const fs::path& path, const QImage& expected) {
    const QImage actual(QFile::decodeName(path.c_str()), "PNG");
    require(actual.size() == expected.size(), "Could not decode snapshot at the original size: " + path.string());
    for (int y = 0; y < actual.height(); ++y) {
        for (int x = 0; x < actual.width(); ++x) {
            require(actual.pixel(x, y) == expected.pixel(x, y), "Replay snapshot changed a pixel: " + path.string());
        }
    }
}

void test_snapshots(const fs::path& folder) {
    expect_save_error({}, "No replay frame");
    require(!fs::exists(folder), "A null frame created a screenshot folder");

    QImage first(3, 2, QImage::Format_ARGB32);
    first.fill(0xff2480f2);
    first.setPixel(0, 0, 0x7055ab10);
    QImage second(3, 2, QImage::Format_ARGB32);
    second.fill(0xff112233);
    second.setPixel(2, 1, 0xffeca852);
    const auto one = boarder::save_replay_snapshot(first);
    const auto two = boarder::save_replay_snapshot(second);
    require(one != two, "Rapid captures reused a screenshot filename");
    require(one.parent_path() == folder && two.parent_path() == folder, "Snapshots escaped the private Pictures folder");
    require(one.extension() == ".png" && two.extension() == ".png", "Snapshots were not named as PNG files");
    check_pixels(one, first);
    check_pixels(two, second);
    for (const auto& entry : fs::directory_iterator(folder)) {
        require(entry.path() == one || entry.path() == two, "Snapshot left a staging file behind");
    }

    fs::rename(folder, folder.parent_path() / "Completed captures");
    write_file(folder, "existing user file");
    expect_save_error(first, folder.string());
    QFile obstruction(folder);
    require(obstruction.open(QIODevice::ReadOnly) && obstruction.readAll() == "existing user file",
            "Snapshot save changed the file blocking its folder");
}
} // namespace

int main(int argc, char** argv) {
    try {
        QTemporaryDir temporary;
        require(temporary.isValid(), "Could not create private XDG fixture");
        const fs::path root(QFile::encodeName(temporary.path()).constData());
        const auto home = root / "home";
        const auto config = root / "xdg config";
        const auto pictures = home / "Private Pictures";
        fs::create_directory(home);
        fs::create_directory(config);
        write_file(config / "user-dirs.dirs", "XDG_PICTURES_DIR=\"$HOME/Private Pictures\"\n");
        require(qputenv("HOME", home.c_str()) && qputenv("XDG_CONFIG_HOME", config.c_str()),
                "Could not set private XDG paths");

        QCoreApplication app(argc, argv);
        require(QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) == QFile::decodeName(pictures.c_str()),
                "Qt did not resolve the private Pictures folder");
        test_snapshots(pictures / "Boarder Zone");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
