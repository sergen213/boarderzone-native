#include "mod_manager.hpp"
#include "launcher_workspace.hpp"
#include "mod_profiles.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSignalBlocker>
#include <QThreadPool>
#include <QVBoxLayout>

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
QString display_path(const fs::path& path) { return QFile::decodeName(path.c_str()); }
fs::path local_path(const QString& path) { return QFile::encodeName(path).toStdString(); }

void show_error(QWidget* parent, const QString& message) {
    QMessageBox box(QMessageBox::Warning, "Mod profiles", message, QMessageBox::Ok, parent);
    box.setTextFormat(Qt::PlainText);
    box.exec();
}

QString dependency_list(const ModEntry& mod) {
    QStringList text;
    for (const auto& [id, minimum] : mod.dependencies) text << QString::fromStdString(id + ":" + minimum);
    return text.join(", ");
}

bool edit_entry(QWidget* parent, ModEntry& mod) {
    QDialog dialog(parent);
    dialog.setWindowTitle(mod.id.empty() ? "Add mod" : "Edit mod");
    auto* form = new QFormLayout(&dialog);
    auto* path_row = new QHBoxLayout;
    auto* directory = new QLineEdit(display_path(mod.directory));
    auto* browse = new QPushButton("Browse…");
    path_row->addWidget(directory);
    path_row->addWidget(browse);
    form->addRow("Overlay directory", path_row);
    auto* id = new QLineEdit(QString::fromStdString(mod.id));
    id->setPlaceholderText("e.g. village-snow");
    form->addRow("Mod ID", id);
    auto* version = new QLineEdit(QString::fromStdString(mod.version));
    form->addRow("Mod version", version);
    auto* minimum = new QLineEdit(QString::fromStdString(mod.min_native));
    form->addRow("Minimum native version", minimum);
    auto* dependencies = new QLineEdit(dependency_list(mod));
    dependencies->setPlaceholderText("e.g. snow:1.0.0, lighting:2.1.0");
    form->addRow("Needs (ID:minimum)", dependencies);
    auto* enabled = new QCheckBox("Enabled");
    enabled->setChecked(mod.enabled);
    form->addRow(enabled);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    QObject::connect(browse, &QPushButton::clicked, &dialog, [&] {
        const auto path = QFileDialog::getExistingDirectory(&dialog, "Choose the folder containing Data or another resource tree",
            directory->text(), QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
        if (!path.isEmpty()) directory->setText(path);
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        try {
            ModEntry result;
            result.id = id->text().trimmed().toStdString();
            result.directory = local_path(directory->text());
            result.enabled = enabled->isChecked();
            result.version = version->text().trimmed().toStdString();
            result.min_native = minimum->text().trimmed().toStdString();
            const auto requirements = dependencies->text().trimmed();
            if (!requirements.isEmpty()) {
                for (const auto& requirement : requirements.split(',')) {
                    const auto pair = requirement.split(':');
                    if (pair.size() != 2 || !result.dependencies.emplace(pair[0].trimmed().toStdString(), pair[1].trimmed().toStdString()).second)
                        throw std::runtime_error("List each dependency once, for example snow:1.0.0, lighting:2.1.0.");
                }
            }
            validate_mod_entry(result);
            mod = std::move(result);
            dialog.accept();
        } catch (const std::exception& error) {
            show_error(&dialog, QString::fromUtf8(error.what()));
        }
    });
    dialog.resize(540, dialog.sizeHint().height());
    return dialog.exec() == QDialog::Accepted;
}

QString describe_conflicts(const ModReport& report) {
    if (report.conflicts.empty()) return "No conflicts between enabled mods.";
    QStringList lines{QString("%1 overlapping resources. Last mod on each line wins:").arg(report.conflicts.size())};
    for (const auto& [key, providers] : report.conflicts) {
        QStringList ids;
        for (const auto& id : providers) ids << QString::fromStdString(id);
        lines << QString::fromStdString(key) + "    " + ids.join(" → ");
    }
    return lines.join('\n');
}

class ModManager final : public QDialog {
public:
    ModManager(QWidget* parent, const fs::path& root) : QDialog(parent), root_(root) {
        setWindowTitle("Mod profiles[*]");
        resize(840, 560);
        worker_.setMaxThreadCount(1);
        auto* layout = tool_.layout();
        tool_.load(root_);
        auto* files = new QHBoxLayout;
        files->addWidget(new QLabel("Profile name"));
        files->addWidget(name_, 1);
        button(files, "New", [this] {
            if (can_discard()) replace_profile({}, {"New profile", {}});
        });
        button(files, "Open…", [this] { open_profile(); });
        button(files, "Save", [this] { save(false); });
        button(files, "Save as…", [this] { save(true); });
        layout->addLayout(files);
        filename_->setTextFormat(Qt::PlainText);
        filename_->setWordWrap(true);
        layout->addWidget(filename_);
        layout->addWidget(new QLabel("Check mods to enable them. Dependencies go first; lower entries override earlier ones."));
        layout->addWidget(mods_, 2);
        auto* controls = new QHBoxLayout;
        button(controls, "Add…", [this] { edit(-1); });
        auto* edit_button = button(controls, "Edit…", [this] { edit(mods_->currentRow()); });
        auto* remove = button(controls, "Remove", [this] {
            const int row = mods_->currentRow();
            profile_.mods.erase(profile_.mods.begin() + row);
            rebuild(row, true);
        });
        auto* up = button(controls, "Move up", [this] { move_mod(-1); });
        auto* down = button(controls, "Move down", [this] { move_mod(1); });
        controls->addStretch();
        button(controls, "Recheck", [this] { check(); });
        layout->addLayout(controls);
        report_->setReadOnly(true);
        report_->setAccessibleName("Mod conflicts and validation");
        layout->addWidget(report_, 1);
        layout->addWidget(safe_);
        auto* preview = new QHBoxLayout;
        courses_->setAccessibleName("Course configuration");
        preview->addWidget(courses_, 1);
        weather_->addItems({"Night", "Day", "Sunset", "Cloudy"});
        weather_->setAccessibleName("Course weather");
        preview->addWidget(weather_);
        preview->addWidget(preview_);
        button(preview, "Close", [this] { reject(); });
        layout->addLayout(preview);

        connect(name_, &QLineEdit::textEdited, this, [this](const QString& name) {
            profile_.name = name.toStdString();
            setWindowModified(true);
        });
        connect(name_, &QLineEdit::editingFinished, this, [this] { check(); });
        const auto selection_changed = [=, this](int row) {
            edit_button->setEnabled(row >= 0);
            remove->setEnabled(row >= 0);
            up->setEnabled(row > 0);
            down->setEnabled(row >= 0 && row + 1 < mods_->count());
        };
        selection_changed(-1);
        connect(mods_, &QListWidget::currentRowChanged, this, selection_changed);
        connect(mods_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) { edit(mods_->row(item)); });
        connect(mods_, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
            profile_.mods[mods_->row(item)].enabled = item->checkState() == Qt::Checked;
            setWindowModified(true);
            check();
        });
        connect(safe_, &QCheckBox::toggled, this, [this] { check(); });
        connect(courses_, &QComboBox::activated, this, [this] {
            preferred_course(safe_->isChecked()) = courses_->currentText();
        });
        connect(preview_, &QPushButton::clicked, this, [this] { launch(); });
        viewer_.setStandardOutputFile(QProcess::nullDevice());
        connect(&viewer_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                setEnabled(true);
                show_error(this, viewer_.errorString());
            }
        });
        connect(&viewer_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
            setEnabled(true);
            auto message = QString::fromUtf8(viewer_.readAllStandardError()).trimmed();
            if (code || status != QProcess::NormalExit) message.prepend("Course preview failed. ");
            if (!message.isEmpty()) show_error(this, message);
        });
        replace_profile({}, {"New profile", {}});
    }

    ~ModManager() override {
        worker_.clear();
        worker_.waitForDone();
    }

private:
    QPushButton* button(QHBoxLayout* layout, const QString& text, auto action) {
        auto* result = new QPushButton(text);
        result->setAutoDefault(false);
        layout->addWidget(result);
        connect(result, &QPushButton::clicked, this, action);
        return result;
    }

    bool can_discard() {
        return !isWindowModified() || QMessageBox::question(this, "Mod profiles", "Discard unsaved profile changes?",
            QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Discard;
    }

    void reject() override {
        if (viewer_.state() == QProcess::NotRunning && can_discard()) QDialog::reject();
    }

    void replace_profile(const fs::path& file, ModProfile profile) {
        file_ = file;
        profile_ = std::move(profile);
        profile_course_.clear();
        name_->setText(QString::fromStdString(profile_.name));
        filename_->setText(file_.empty() ? "Not saved" : display_path(file_));
        rebuild(0, false);
    }

    void open_profile() {
        if (!can_discard()) return;
        const auto path = QFileDialog::getOpenFileName(this, "Open mod profile", display_path(file_), "Mod profiles (*.json)",
            nullptr, QFileDialog::DontResolveSymlinks);
        if (path.isEmpty()) return;
        try {
            const auto file = local_path(path);
            replace_profile(file, load_mod_profile(file));
        } catch (const std::exception& error) {
            show_error(this, QString::fromUtf8(error.what()));
        }
    }

    bool save(bool save_as) {
        auto file = file_;
        if (save_as || file.empty()) {
            const auto path = QFileDialog::getSaveFileName(this, "Save profile outside game and mod folders",
                display_path(file), "Mod profiles (*.json)", nullptr, QFileDialog::DontResolveSymlinks);
            if (path.isEmpty()) return false;
            file = local_path(path);
        }
        try {
            save_mod_profile(file, profile_, root_);
            file_ = std::move(file);
            filename_->setText(display_path(file_));
            setWindowModified(false);
            return true;
        } catch (const std::exception& error) {
            show_error(this, QString::fromUtf8(error.what()));
            return false;
        }
    }

    void edit(int row) {
        const bool adding = row < 0;
        ModEntry mod = adding ? ModEntry{} : profile_.mods[row];
        if (!edit_entry(this, mod)) return;
        if (adding) {
            row = mods_->count();
            profile_.mods.push_back(std::move(mod));
        } else {
            profile_.mods[row] = std::move(mod);
        }
        rebuild(row, true);
    }

    void move_mod(int delta) {
        const int row = mods_->currentRow();
        std::swap(profile_.mods[row], profile_.mods[row + delta]);
        rebuild(row + delta, true);
    }

    void rebuild(int row, bool modified) {
        setWindowModified(modified);
        mods_->clear();
        {
            const QSignalBlocker blocker(mods_);
            for (const auto& mod : profile_.mods) {
                auto label = QString::fromStdString(mod.id + "  " + mod.version);
                if (!mod.dependencies.empty()) label += "    needs " + dependency_list(mod);
                label += "    " + display_path(mod.directory);
                auto* item = new QListWidgetItem(label, mods_);
                item->setCheckState(mod.enabled ? Qt::Checked : Qt::Unchecked);
            }
        }
        mods_->setCurrentRow(std::min(row, mods_->count() - 1));
        check();
    }

    QString& preferred_course(bool safe) {
        return safe ? original_course_ : profile_course_;
    }

    void check() {
        const bool safe = safe_->isChecked();
        const auto revision = ++revision_;
        courses_->setEnabled(false);
        preview_->setEnabled(false);
        report_->setPlainText("Checking resources…");
        worker_.clear();
        worker_.start([this, revision, safe, profile = safe ? ModProfile{"Originals", {}} : profile_] {
            QString message;
            QStringList courses;
            try {
                const auto report = inspect_mod_profile(root_, profile);
                message = safe ? "Safe mode: original resources only." : describe_conflicts(report);
                for (const auto& course : report.courses) courses << QString::fromStdString(course);
                if (courses.isEmpty()) message += "\nNo course configurations found.";
            } catch (const std::exception& error) {
                message = QString::fromUtf8(error.what());
            }
            QMetaObject::invokeMethod(this, [this, revision, safe, message, courses] {
                if (revision != revision_) return;
                auto& preferred = preferred_course(safe);
                courses_->clear();
                courses_->addItems(courses);
                courses_->setCurrentText(preferred.isEmpty() ? preferred_course(!safe) : preferred);
                const bool available = !courses.isEmpty();
                if (available && preferred.isEmpty()) preferred = courses_->currentText();
                report_->setPlainText(message);
                courses_->setEnabled(available);
                preview_->setEnabled(available);
            });
        });
    }

    void launch() {
        QStringList arguments{"--game-dir", display_path(root_)};
        if (safe_->isChecked()) {
            arguments << "--safe-mode";
        } else {
            if (isWindowModified() || file_.empty()) {
                if (QMessageBox::question(this, "Mod profiles", "Save this profile for preview?",
                    QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Save) != QMessageBox::Save || !save(false)) return;
            }
            arguments << "--profile" << display_path(file_);
        }
        arguments << "--view-course" << courses_->currentText() << "--weather" << weather_->currentText().toLower();
        setEnabled(false);
        viewer_.start(QCoreApplication::applicationFilePath(), arguments);
    }

    const fs::path root_;
    LauncherTool tool_{this};
    fs::path file_;
    ModProfile profile_;
    QThreadPool worker_;
    QProcess viewer_;
    unsigned revision_ = 0;
    QString original_course_, profile_course_;
    QLineEdit* name_ = new QLineEdit;
    QLabel* filename_ = new QLabel;
    QListWidget* mods_ = new QListWidget;
    QPlainTextEdit* report_ = new QPlainTextEdit;
    QCheckBox* safe_ = new QCheckBox("Safe mode — check and preview original files only");
    QComboBox* courses_ = new QComboBox;
    QComboBox* weather_ = new QComboBox;
    QPushButton* preview_ = new QPushButton("Preview course");
};
} // namespace

void show_mod_manager(QWidget* parent, const fs::path& root) {
    ModManager(parent, root).exec();
}
} // namespace boarder
