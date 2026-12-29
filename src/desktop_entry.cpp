#include "desktop_entry.hpp"
#include "launcher_payload.hpp"
#include <QFile>
#include <QResource>
#include <QTemporaryFile>
#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <utility>

// Keep the generated resource symbol in the global namespace, including in CLI imports.
static void initialize_launcher_icon() {
    static const bool initialized = [] {
        Q_INIT_RESOURCE(launcher_icon);
        return true;
    }();
    (void)initialized;
}

namespace boarder {
namespace {
constexpr auto desktop_name = "io.github.sergen213.BoarderZoneNative.desktop";
constexpr auto icon_name = "io.github.sergen213.BoarderZoneNative.svg";
constexpr char desktop_group[] = "[Desktop Entry]\n";
constexpr qsizetype desktop_group_size = sizeof(desktop_group) - 1;
constexpr auto management_key = "X-BoarderZoneNative-Managed=true\n";
constexpr char packaged_exec[] = "\nExec=boarderzone-native";
constexpr qsizetype packaged_exec_size = sizeof(packaged_exec) - 1;

fs::path data_home() {
    if (const auto* data = std::getenv("XDG_DATA_HOME"); data && fs::path(data).is_absolute())
        return data;
    if (const auto* home = std::getenv("HOME"); home && fs::path(home).is_absolute())
        return fs::path(home) / ".local/share";
    throw std::runtime_error("Set XDG_DATA_HOME or HOME to an absolute path to install the application shortcut");
}

[[noreturn]] void conflict(const fs::path& path) {
    throw std::runtime_error("Refusing to replace an existing file or link at " + path.string());
}

fs::path ensure_directory(fs::path path, bool parents = false) {
    const auto status = fs::symlink_status(path);
    if (fs::is_directory(status)) return path;
    if (fs::exists(status)) conflict(path);
    if (parents) fs::create_directories(path);
    else fs::create_directory(path);
    if (!fs::is_directory(fs::symlink_status(path))) conflict(path);
    return path;
}

std::optional<QByteArray> read_existing(const fs::path& path, qint64 limit) {
    const auto status = fs::symlink_status(path);
    if (!fs::exists(status)) return std::nullopt;
    if (!fs::is_regular_file(status)) conflict(path);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("Could not read " + path.string() + ": " + file.errorString().toStdString());
    auto bytes = file.read(limit);
    if (file.error() != QFileDevice::NoError)
        throw std::runtime_error("Could not read " + path.string() + ": " + file.errorString().toStdString());
    return bytes;
}

void publish(const fs::path& path, const QByteArray& bytes, const std::optional<QByteArray>& previous) {
    if (previous == bytes) return;
    QTemporaryFile staging(QFile::decodeName((path.parent_path() / ".boarderzone-native.XXXXXX").c_str()));
    if (!staging.open() || staging.write(bytes) != bytes.size() || !staging.flush())
        throw std::runtime_error("Could not write " + path.string() + ": " + staging.errorString().toStdString());
    const auto temporary = QFile::encodeName(staging.fileName()).toStdString();
    if (temporary.empty())
        throw std::runtime_error("Could not prepare " + path.string() + ": " + staging.errorString().toStdString());
    staging.close();
    if (previous) {
        // Recheck the managed contents after staging, before replacing the entry.
        if (read_existing(path, previous->size() + 1) != previous) conflict(path);
        fs::rename(temporary, path);
    } else {
        // Publish atomically without replacing a file that appeared while staging.
        std::error_code error;
        fs::create_hard_link(temporary, path, error);
        if (error == std::errc::file_exists && read_existing(path, bytes.size() + 1) == bytes) return;
        if (error) throw fs::filesystem_error("Could not publish launcher file", path, error);
    }
}

void append_exec_path(QByteArray& line, const fs::path& path) {
    line += '"';
    // The desktop file parser removes string escapes before the Exec parser removes quoting.
    for (const char c : path.native()) {
        switch (c) {
        case '"': case '$': case '`': line += "\\\\"; line += c; break;
        case '\\': line += "\\\\\\\\"; break;
        case '%': line += "%%"; break;
        case '\t': line += "\\t"; break;
        case '\n': line += "\\n"; break;
        case '\r': line += "\\r"; break;
        default: line += c; break;
        }
    }
    line += '"';
}

qsizetype desktop_group_body(const QByteArray& entry) {
    if (entry.startsWith(desktop_group)) return desktop_group_size;
    const auto group = entry.indexOf("\n[Desktop Entry]\n");
    return group < 0 ? -1 : group + 1 + desktop_group_size;
}

bool managed_entry(const QByteArray& entry) {
    const auto body = desktop_group_body(entry);
    return body >= 0 && QByteArrayView(entry).sliced(body).startsWith(management_key);
}

QByteArray launcher_resource(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("Could not open packaged launcher resource " + path.toStdString());
    auto bytes = file.readAll();
    if (bytes.isEmpty() || file.error() != QFileDevice::NoError)
        throw std::runtime_error("Could not read packaged launcher resource " + path.toStdString());
    return bytes;
}

QByteArray desktop_entry(QByteArray entry, const LauncherPayload& payload, const fs::path& game_directory) {
    const auto body = desktop_group_body(entry);
    if (body < 0) throw std::runtime_error("The packaged launcher has no Desktop Entry group");
    const auto exec = entry.indexOf(packaged_exec, body - 1);
    const auto next_group = entry.indexOf("\n[", body - 1);
    const auto exec_end = exec + packaged_exec_size;
    if (exec < 0 || (next_group >= 0 && exec >= next_group) ||
        (exec_end < entry.size() && entry[exec_end] != '\n'))
        throw std::runtime_error("The packaged launcher has no Exec=boarderzone-native line");

    QByteArray command("Exec=");
    if (payload.appimage) command += "/usr/bin/env APPIMAGE_EXTRACT_AND_RUN=1 ";
    // A fixed first executable permits '=' and escaped '%' anywhere in the installed path.
    // setsid detaches from the caller's terminal and passes arguments through without a shell.
    command += "/usr/bin/setsid -- ";
    append_exec_path(command, payload.executable);
    command += " --game-dir ";
    append_exec_path(command, game_directory);
    entry.replace(exec + 1, packaged_exec_size - 1, command);
    entry.insert(body, management_key);
    return entry;
}
} // namespace

void install_desktop_entry(const fs::path& game_directory) {
    if (game_directory.empty() || !fs::is_directory(game_directory))
        throw std::runtime_error("The game directory does not exist: " + game_directory.string());
    const auto game = fs::absolute(game_directory);
    initialize_launcher_icon();
    const auto icon_bytes = launcher_resource(QStringLiteral(":/launcher/icon.svg"));
    auto packaged_entry = launcher_resource(QStringLiteral(":/launcher/launcher.desktop"));

    const auto data = ensure_directory(data_home(), true);
    const auto entry = ensure_directory(data / "applications") / desktop_name;
    const auto previous_entry = read_existing(entry, 64 * 1024);
    if (previous_entry && *previous_entry != packaged_entry && !managed_entry(*previous_entry)) conflict(entry);
    const auto icons = ensure_directory(data / "icons");
    const auto scalable = ensure_directory(ensure_directory(icons / "hicolor") / "scalable");
    const auto icon_target = ensure_directory(scalable / "apps") / icon_name;
    const auto previous_icon = read_existing(icon_target, icon_bytes.size() + 1);
    if (previous_icon && *previous_icon != icon_bytes) conflict(icon_target);

    const auto app = ensure_directory(data / "boarderzone-native");
    const auto payload = install_launcher_payload(ensure_directory(app / "launcher"));
    const auto entry_bytes = desktop_entry(std::move(packaged_entry), payload, game);
    publish(icon_target, icon_bytes, previous_icon);
    publish(entry, entry_bytes, previous_entry);
}
} // namespace boarder
