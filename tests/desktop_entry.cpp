#include "desktop_entry.hpp"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
namespace fs = std::filesystem;
constexpr auto desktop_name = "io.github.sergen213.BoarderZoneNative.desktop";
constexpr auto icon_name = "io.github.sergen213.BoarderZoneNative.svg";

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

QString name(const fs::path& path) { return QFile::decodeName(path.c_str()); }

QByteArray read_file(const fs::path& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Could not read " + path.string());
    return file.readAll();
}

void write_file(const fs::path& path, const QByteArray& bytes) {
    QFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
            "Could not write " + path.string());
}

bool run(const QString& program, const QStringList& args, const QProcessEnvironment& environment,
         QByteArray& output) {
    QProcess process;
    process.setProcessEnvironment(environment);
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(program, args);
    require(process.waitForStarted() && process.waitForFinished(5000),
            "Could not run " + program.toStdString() + ": " + process.errorString().toStdString());
    output = process.readAll();
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

void test_installation() {
    QTemporaryDir temporary;
    require(temporary.isValid(), "Could not create test directory");
    const fs::path root(QFile::encodeName(temporary.path()).toStdString());
    const auto data = root / "xdg data=ice%u '$雪'";
    const auto home = root / "home";
    const auto first_game = root / "first-game";
    const auto game = root / "Ice %f %% '雪' &; $cash `tick` \"quote\" \\ [*?] #~(x)\t";
    const auto source = root / "source" / "boarderzone-native";
    fs::create_directories(source.parent_path());
    fs::create_directory(home);
    fs::create_directory(first_game);
    fs::create_directory(game);
    fs::copy_file(fs::canonical("/proc/self/exe"), source);

    auto environment = QProcessEnvironment::systemEnvironment();
    environment.remove("APPIMAGE");
    environment.remove("APPDIR");
    environment.remove("DISPLAY");
    environment.remove("WAYLAND_DISPLAY");
    environment.insert("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + name(root / "no-session-bus"));
    environment.insert("HOME", name(home));
    environment.insert("XDG_DATA_HOME", name(data));
    const auto install = [&](const fs::path& directory, bool expected = true) {
        QByteArray output;
        const bool installed = run(name(source), {"--install", name(directory)}, environment, output);
        require(installed == expected, "Unexpected shortcut installer result: " + output.toStdString());
    };

    QFile packaged(QStringLiteral(":/launcher/launcher.desktop"));
    require(packaged.open(QIODevice::ReadOnly), "Could not read the packaged desktop entry");
    const auto packaged_entry = packaged.readAll();
    const auto desktop = data / "applications" / desktop_name;
    const auto icon = data / "icons/hicolor/scalable/apps" / icon_name;
    fs::create_directories(desktop.parent_path());
    write_file(desktop, packaged_entry);
    install(first_game);
    const auto first_entry = read_file(desktop);
    auto upgraded = first_entry;
    const auto exec = upgraded.indexOf("\nExec=");
    const auto end = upgraded.indexOf('\n', exec + 1);
    require(exec >= 0 && end > exec && first_entry != packaged_entry && read_file(icon).contains("<svg"),
            "The packaged shortcut was not upgraded to a launcher with its icon");
    upgraded.replace(exec + 1, end - exec - 1, "Exec=boarderzone-native");
    upgraded.replace("X-BoarderZoneNative-Managed=true\n", "");
    require(upgraded == packaged_entry, "Upgrade changed other keys in the packaged shortcut");
    const auto original_desktop = root / "first-entry.desktop";
    fs::create_hard_link(desktop, original_desktop);
    install(first_game);
    require(fs::equivalent(desktop, original_desktop), "Repeating the same install replaced the shortcut");
    install(game);
    const auto updated_entry = read_file(desktop);
    require(updated_entry != first_entry && !fs::equivalent(desktop, original_desktop) &&
            read_file(original_desktop) == first_entry,
            "Changing the game directory did not atomically replace the shortcut");
    install(root / "missing-game", false);
    require(read_file(desktop) == updated_entry, "An invalid game target disturbed the installed shortcut");

    const auto blocked = root / "blocked";
    environment.insert("XDG_DATA_HOME", name(blocked));
    const auto blocked_entry = blocked / "applications" / desktop_name;
    fs::create_directories(blocked_entry.parent_path());
    const auto custom_entry = packaged_entry + "X-Custom-Entry=true\n";
    write_file(blocked_entry, custom_entry);
    install(game, false);
    require(read_file(blocked_entry) == custom_entry, "A customized desktop file was overwritten");
    const auto unrelated = root / "unrelated";
    fs::rename(blocked_entry, unrelated);
    fs::create_symlink(unrelated, blocked_entry);
    install(game, false);
    require(fs::is_symlink(blocked_entry) && read_file(unrelated) == custom_entry,
            "The installer replaced a link or altered its target");
    fs::remove(blocked_entry);
    const auto outside = root / "outside";
    fs::create_directory(outside);
    fs::create_directory_symlink(outside, blocked / "boarderzone-native");
    install(game, false);
    require(fs::is_empty(outside) && !fs::exists(blocked_entry),
            "The installer followed a link for its private payload directory");

    environment.insert("XDG_DATA_HOME", "relative-directory-is-invalid");
    install(game);
    require(fs::is_regular_file(home / ".local/share/applications" / desktop_name),
            "An invalid XDG_DATA_HOME did not fall back to the private home directory");

    fs::remove(source);
    const auto gio = QStandardPaths::findExecutable("gio");
    if (gio.isEmpty()) {
        std::cout << "gio not installed; skipped launching the desktop file\n";
        return;
    }
    const auto report = root / "game-directory-received";
    environment.insert("XDG_DATA_HOME", name(data));
    environment.insert("BOARDER_TEST_DESKTOP_REPORT", name(report));
    QByteArray output;
    const bool launched = run(gio, {"launch", name(desktop)}, environment, output);
    require(launched, "Desktop launch failed: " + output.toStdString());
    QElapsedTimer timeout;
    timeout.start();
    while (!fs::exists(report) && timeout.elapsed() < 3000) QThread::msleep(10);
    require(read_file(report) == QByteArray::fromStdString(game.native()),
            "The shortcut did not pass the exact game directory after removal of the source executable");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--install") {
            boarder::install_desktop_entry(argv[2]);
        } else if (argc == 3 && std::string_view(argv[1]) == "--game-dir") {
            const auto report = qgetenv("BOARDER_TEST_DESKTOP_REPORT");
            QSaveFile output(QFile::decodeName(report));
            const QByteArray directory(argv[2]);
            require(!report.isEmpty() && output.open(QIODevice::WriteOnly) &&
                    output.write(directory) == directory.size() && output.commit(),
                    "Could not report the shortcut's game directory");
        } else {
            QCoreApplication app(argc, argv);
            test_installation();
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
