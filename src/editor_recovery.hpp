#pragma once

#include "asset_recovery.hpp"
#include <QMessageBox>
#include <QPushButton>
#include <stdexcept>

namespace boarder {
class EditorRecovery {
    QWidget* parent_;
    AssetRecovery slot_;
    bool warned_ = false;

    bool attempt(auto operation) {
        try {
            operation();
            warned_ = false;
            return true;
        } catch (const std::exception& error) {
            if (!warned_) {
                warned_ = true;
                QMessageBox box(QMessageBox::Warning, QObject::tr("Cannot update Studio recovery"),
                    QObject::tr("The recovery copy may be out of date. Save your work before closing.\n\n%1")
                        .arg(QString::fromUtf8(error.what())), QMessageBox::Ok, parent_);
                box.setTextFormat(Qt::PlainText);
                box.exec();
            }
            return false;
        }
    }
public:
    EditorRecovery(QWidget* parent, const CourseProject& course, StudioAsset asset)
        : parent_(parent), slot_(course, asset) {}

    // Called once before entering the editor. A cancelled or failed restore
    // leaves the previous session's copy intact and the editor unopened.
    bool open(auto restore) {
        if (!slot_.pending()) return true;
        QMessageBox box(QMessageBox::Question, QObject::tr("Recover Studio edits"),
            QObject::tr("Restore unsaved changes to %1? The saved asset will not change.")
                .arg(QString::fromStdString(std::string(slot_.key()))),
            QMessageBox::Discard | QMessageBox::Cancel, parent_);
        box.setTextFormat(Qt::PlainText);
        auto* button = box.addButton(QObject::tr("Restore"), QMessageBox::AcceptRole);
        box.setDefaultButton(button);
        box.exec();
        if (box.clickedButton() == button) {
            restore(slot_.key(), slot_.data());
            slot_.accept();
            return true;
        }
        if (box.standardButton(box.clickedButton()) != QMessageBox::Discard) return false;
        slot_.discard();
        return true;
    }
    bool open_model(auto& model) {
        return open([&](std::string_view key, std::string_view data) {
            if (key != model.key()) throw std::runtime_error("The course now uses a different map");
            model.restore_recovery(data);
        });
    }
    void sync(bool dirty, std::string_view key, auto encode) {
        attempt([&] {
            if (dirty) slot_.store(key, encode());
            else slot_.discard();
        });
    }
    void sync(const auto& model) {
        sync(model.dirty(), model.key(), [&] { return model.recovery_data(); });
    }
    bool discard() {
        try {
            slot_.discard();
            warned_ = false;
            return true;
        } catch (const std::exception& error) {
            // Never trap the user in a modal editor after a concurrent
            // change, and never force-delete the other writer's copy.
            QMessageBox box(QMessageBox::Warning, QObject::tr("Recovery copy not removed"),
                QObject::tr("%1\n\nContinue without removing the recovery file?").arg(QString::fromUtf8(error.what())),
                QMessageBox::Yes | QMessageBox::Cancel, parent_);
            box.setTextFormat(Qt::PlainText);
            box.setDefaultButton(QMessageBox::Cancel);
            return box.exec() == QMessageBox::Yes;
        }
    }
};
} // namespace boarder
