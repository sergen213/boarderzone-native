#include "replay_snapshot.hpp"

#include <QDateTime>
#include <QImage>
#include <QImageWriter>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <cerrno>
#include <fcntl.h>
#include <stdio.h>
#include <stdexcept>
#include <string>
#include <system_error>

namespace boarder {
namespace fs = std::filesystem;

fs::path save_replay_snapshot(const QImage& frame) {
    if (frame.isNull()) throw std::runtime_error("No replay frame to save");

    const auto pictures = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (pictures.isEmpty()) throw std::runtime_error("Cannot locate the Pictures folder for replay screenshots");
    const auto folder = fs::path(QFile::encodeName(pictures).constData()) / "Boarder Zone";
    std::error_code error;
    fs::create_directories(folder, error);
    if (error) throw std::system_error(error, "Cannot create replay screenshot folder " + folder.string());

    QTemporaryFile staging(QFile::decodeName((folder / ".snapshot-XXXXXX").c_str()));
    if (!staging.open()) {
        throw std::runtime_error("Cannot open replay screenshot in " + folder.string() + ": " +
                                 staging.errorString().toStdString());
    }
    QImageWriter writer(&staging, "PNG");
    if (!writer.write(frame)) {
        const auto reason = staging.error() == QFileDevice::NoError ? writer.errorString() : staging.errorString();
        throw std::runtime_error("Cannot write replay screenshot in " + folder.string() + ": " + reason.toStdString());
    }
    if (!staging.flush()) {
        throw std::runtime_error("Cannot write replay screenshot in " + folder.string() + ": " +
                                 staging.errorString().toStdString());
    }
    const auto temporary = QFile::encodeName(staging.fileName());
    if (temporary.isEmpty()) {
        throw std::runtime_error("Cannot stage replay screenshot in " + folder.string() + ": " +
                                 staging.errorString().toStdString());
    }

    const auto stem = "Replay " + QDateTime::currentDateTime().toString("yyyy-MM-dd HH-mm-ss.zzz").toStdString();
    // Publish the complete PNG without replacing any entry, including concurrent captures.
    for (unsigned suffix = 0;; ++suffix) {
        auto target = folder / (stem + (suffix ? "-" + std::to_string(suffix) : "") + ".png");
        if (::renameat2(AT_FDCWD, temporary.constData(), AT_FDCWD, target.c_str(), RENAME_NOREPLACE) == 0) {
            staging.setAutoRemove(false);
            return target;
        }
        const int failure = errno;
        if (failure != EEXIST) {
            throw std::system_error(failure, std::generic_category(), "Cannot save replay screenshot " + target.string());
        }
    }
}
} // namespace boarder
