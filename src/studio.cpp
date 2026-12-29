#include "studio.hpp"
#include "landscape_editor.hpp"
#include "material_editor.hpp"
#include "material_audio_editor.hpp"
#include "route_editor.hpp"
#include "course_project.hpp"
#include "course_assets.hpp"
#include "new_downhill.hpp"
#include "scene_transform.hpp"
#include "track_validation.hpp"
#include "world_config.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <map>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace boarder {
namespace {
QString bytes(const std::string& value) {
    return QString::fromLatin1(value.data(), static_cast<qsizetype>(value.size()));
}

struct PointSpan { std::size_t begin, end; };
// The shared scene reader has checked the array's grammar. Keep each point's
// original byte range so moving one never reformats its neighbours.
std::vector<PointSpan> point_spans(const std::string& value) {
    std::vector<PointSpan> spans;
    auto cursor = value.find('{') + 1;
    while ((cursor = value.find('{', cursor)) != value.npos) {
        const auto end = value.find('}', cursor) + 1;
        spans.push_back({cursor, end});
        cursor = end;
    }
    return spans;
}

enum class Action { edit, insert, remove };
enum class Preview { scenery, ride, record };

class Studio final : public QDialog {
    CourseProject course_;
    QLineEdit* paths_ = new QLineEdit(this);
    QComboBox* weather_ = new QComboBox(this);
    QLineEdit* search_ = new QLineEdit(this);
    QTreeWidget* scene_ = new QTreeWidget(this);
    QTreeWidget* properties_ = new QTreeWidget(this);
    QLabel* status_ = new QLabel(this);
    QPushButton *save_, *undo_, *redo_, *preview_, *clone_, *edit_, *insert_, *remove_;
    QPushButton *terrain_, *materials_, *routes_, *audio_, *play_, *record_route_, *transform_;
    QPushButton *create_, *from_scratch_, *open_, *assets_, *checks_;
    QProcess viewer_;
    Preview preview_mode_ = Preview::scenery;

    static constexpr auto index_role = Qt::UserRole;
    static constexpr int detail_role = Qt::UserRole + 1;

    void report(const QString& message) {
        QMessageBox error(QMessageBox::Warning, tr("Boarder Zone Studio"), message, QMessageBox::Ok, this);
        error.setTextFormat(Qt::PlainText);
        error.exec();
    }
    void run(auto operation) {
        try { operation(); }
        catch (const std::exception& error) { report(QString::fromUtf8(error.what())); }
    }
    QPushButton* button(QHBoxLayout* row, const QString& title, auto operation, QKeySequence shortcut = {}) {
        auto* result = new QPushButton(title, this);
        result->setAutoDefault(false);
        if (!shortcut.isEmpty()) result->setShortcut(shortcut);
        connect(result, &QPushButton::clicked, this, [this, operation] { run(operation); });
        row->addWidget(result);
        return result;
    }
    bool discard() {
        return !course_.dirty() || QMessageBox::question(this, tr("Unsaved changes"),
            tr("Discard unsaved edits in all weather variants and shared objects?"),
            QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Discard;
    }
    void reject() override {
        if (viewer_.state() != QProcess::NotRunning) {
            report(tr("Close the preview first."));
            return;
        }
        if (!discard()) return;
        run([this] {
            if (course_.dirty()) course_.discard_recovery();
            QDialog::reject();
        });
    }
    void update_state(const QString& message = {}) {
        const bool dirty = course_.dirty();
        const auto mode = course_mode(course_.course());
        const bool ready = !dirty && viewer_.state() == QProcess::NotRunning;
        const bool downhill = ready && mode == CourseMode::Downhill;
        setWindowModified(dirty);
        undo_->setEnabled(course_.can_undo());
        redo_->setEnabled(course_.can_redo());
        save_->setEnabled(dirty);
        preview_->setEnabled(ready);
        terrain_->setEnabled(ready);
        materials_->setEnabled(ready);
        play_->setEnabled(ready && mode != CourseMode::Preview);
        record_route_->setEnabled(downhill);
        routes_->setEnabled(downhill);
        audio_->setEnabled(ready);
        open_->setEnabled(ready);
        create_->setEnabled(downhill);
        from_scratch_->setEnabled(ready);
        assets_->setEnabled(ready);
        checks_->setEnabled(ready);
        status_->setText(!message.isEmpty() ? message : dirty ? tr("Unsaved edits · Save before preview") :
                         course_.has_overlay() ? tr("Viewing saved project") : tr("Original course · No saved edits"));
    }
    void edit_map(void (*open)(QWidget*, const CourseProject&)) {
        course_.validate();
        open(this, course_);
        course_.refresh_overlay();
        update_state();
    }
    void preview(Preview mode) {
        if (mode == Preview::ride) validate_trick_course(course_.validate(), course_.course());
        else course_.validate();
        QStringList arguments{"--game-dir", QString::fromStdString(course_.root().string())};
        if (mode == Preview::record)
            arguments << "--record-ai-path" << QString::fromStdString(course_.project().string());
        else if (course_.has_overlay())
            arguments << "--overlay" << QString::fromStdString(course_.project().string());
        arguments << (mode == Preview::scenery ? "--view-course" : "--play-course")
                  << QString::fromStdString(course_.course()) << "--weather" << weather_->currentText();
        preview_mode_ = mode;
        viewer_.start(QApplication::applicationFilePath(), arguments);
        update_state(mode == Preview::record ? tr("Recording AI route · Ride through the finish") :
                     mode == Preview::ride ? tr("Playtest · Esc opens the ride menu") :
                                             tr("3D viewer · Press F to fly, Esc to close"));
    }
    void preview_finished(int code, QProcess::ExitStatus state) {
        const auto diagnostics = QString::fromUtf8(viewer_.readAllStandardError());
        const auto output = viewer_.readAllStandardOutput();
        update_state();
        const bool recording = preview_mode_ == Preview::record;
        if (code || state != QProcess::NormalExit) {
            report((recording ? tr("AI route recording failed.\n") : tr("Course preview failed.\n")) +
                   diagnostics.right(2000));
            return;
        }
        if (!recording) return;
        run([&] {
            const auto result = nlohmann::json::parse(output.begin(), output.end());
            const auto saved = result.find("ai_route");
            if (saved == result.end()) {
                update_state(tr("No AI route saved"));
                return;
            }
            course_.refresh_overlay();
            update_state(tr("Saved AI route %1 · %2 samples")
                             .arg(QString::fromStdString(saved->at("key").get<std::string>()))
                             .arg(saved->at("points").get<qulonglong>()));
        });
    }
    void load_weather() {
        paths_->setText(QString::fromStdString(course_.course() + "  →  " + course_.project().string()));
        paths_->setCursorPosition(0);
        const QSignalBlocker guard(weather_);
        const auto previous = weather_->currentText();
        weather_->clear();
        for (const auto& doc : course_.documents()) if (!doc.weather.empty()) weather_->addItem(bytes(doc.weather));
        weather_->setCurrentText(previous.isEmpty() ? "night" : previous);
    }
    int weather_index() const { return weather_->currentIndex() + 1; }

    static int index(QTreeWidgetItem* item) {
        return item && item->data(0, index_role).isValid() ? item->data(0, index_role).toInt() : -1;
    }
    static int detail(QTreeWidgetItem* item) {
        return item && item->data(0, detail_role).isValid() ? item->data(0, detail_role).toInt() : -1;
    }
    const Setting& record() const {
        auto* item = scene_->currentItem();
        return course_.documents().at(index(item)).records.at(detail(item));
    }
    void filter() {
        const auto query = search_->text().trimmed();
        for (int i = 0; i < scene_->topLevelItemCount(); ++i) {
            auto* group = scene_->topLevelItem(i);
            const bool all = group->text(0).contains(query, Qt::CaseInsensitive);
            bool any = false;
            for (int j = 0; j < group->childCount(); ++j) {
                auto* item = group->child(j);
                const bool visible = all || item->text(0).contains(query, Qt::CaseInsensitive);
                item->setHidden(!visible);
                any |= visible;
            }
            group->setHidden(!any);
            if (any && !query.isEmpty()) group->setExpanded(true);
        }
        if (auto* selected = scene_->currentItem(); selected && selected->isHidden()) scene_->setCurrentItem(nullptr);
    }
    void rebuild(int selected_doc, int selected_record) {
        const QSignalBlocker guard(scene_);
        scene_->clear();
        QTreeWidgetItem* selection = nullptr;
        auto group = [&](const QString& title) {
            auto* item = new QTreeWidgetItem(scene_, QStringList{title});
            item->setFlags(item->flags() & ~Qt::ItemIsSelectable);
            return item;
        };
        auto* level = group(tr("Level_Data · %1").arg(weather_->currentText()));
        level->setExpanded(true);
        std::map<std::string, QTreeWidgetItem*> classes;
        for (int doc : {weather_index(), 0}) {
            const auto& records = course_.documents()[doc].records;
            for (std::size_t i = 0; i < records.size(); ++i) {
                const auto& entry = records[i];
                auto* parent = level;
                QString label = bytes(entry.name);
                if (!doc) {
                    auto& category = classes[entry.name];
                    if (!category) category = group(label);
                    parent = category;
                    label = tr("#%1").arg(i + 1);
                    for (const auto* key : {"name", "loc"})
                        if (auto* field = find_setting(entry.children, key)) label += "  " + bytes(field->value).left(160);
                }
                auto* item = new QTreeWidgetItem(parent, QStringList{label});
                item->setData(0, index_role, doc);
                item->setData(0, detail_role, static_cast<int>(i));
                if (doc == selected_doc && static_cast<int>(i) == selected_record) selection = item;
            }
        }
        for (auto& [key, category] : classes)
            category->setText(0, tr("%1  (%2)").arg(bytes(key)).arg(category->childCount()));
        filter();
        if (selection && !selection->isHidden()) {
            selection->parent()->setExpanded(true);
            scene_->setCurrentItem(selection);
            scene_->scrollToItem(selection);
        }
        inspect();
        update_state();
    }
    void after_change() {
        auto* current = scene_->currentItem();
        rebuild(index(current), detail(current));
        course_.autosave();
    }
    bool recover(CourseProject& project) {
        if (!project.has_recovery()) return true;
        QMessageBox question(QMessageBox::Question, tr("Recover Studio edits"),
            tr("Restore unsaved object and weather edits from this project? The saved course will not change."),
            QMessageBox::Discard | QMessageBox::Cancel, this);
        auto* restore = question.addButton(tr("Restore"), QMessageBox::AcceptRole);
        question.setDefaultButton(restore);
        question.exec();
        if (question.clickedButton() == restore) project.restore_recovery();
        else if (question.standardButton(question.clickedButton()) == QMessageBox::Discard) project.discard_recovery();
        else return false;
        return true;
    }
    void track_switched() {
        load_weather();
        search_->clear();
        rebuild(0, 0);
    }
    void new_course() {
        QDialog dialog(this);
        dialog.setWindowTitle(tr("New course from scratch"));
        auto* form = new QFormLayout(&dialog);
        auto* id = new QLineEdit(&dialog);
        id->setPlaceholderText(tr("Letters, digits, _ or -"));
        form->addRow(tr("&Level ID"), id);
        auto* mode = new QComboBox(&dialog);
        mode->addItem(tr("Downhill"), int(CourseMode::Downhill));
        mode->addItem(tr("Big Air"), int(CourseMode::BigAir));
        mode->addItem(tr("Halfpipe"), int(CourseMode::Halfpipe));
        form->addRow(tr("&Event"), mode);
        auto* length = new QComboBox(&dialog);
        for (const int units : {384, 640, 1024}) length->addItem(tr("%1 units").arg(units), units);
        form->addRow(tr("&Run length"), length);
        auto* grade = new QSpinBox(&dialog);
        grade->setRange(25, 45);
        grade->setSuffix(tr("%"));
        form->addRow(tr("&Grade"), grade);
        auto* hint = new QLabel(&dialog);
        hint->setWordWrap(true);
        form->addRow(hint);
        const auto selected_mode = [mode] { return static_cast<CourseMode>(mode->currentData().toInt()); };
        const auto reset_design = [selected_mode, length, grade, hint] {
            const DownhillDesign defaults;
            const bool downhill = selected_mode() == CourseMode::Downhill;
            length->setCurrentIndex(length->findData(downhill ? defaults.length : DownhillDesign::trick_length));
            grade->setValue(downhill ? defaults.grade : DownhillDesign::trick_grade);
            length->setEnabled(downhill);
            grade->setEnabled(downhill);
            hint->setText(downhill
                ? tr("Use Landscape and Materials to edit the slope, and AI routes to edit opponent paths.")
                : tr("Starting length and grade are fixed. Shape the venue in Landscape and paint snow in Materials."));
        };
        connect(mode, &QComboBox::currentIndexChanged, &dialog, reset_design);
        reset_design();
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        auto* create = buttons->button(QDialogButtonBox::Ok);
        create->setText(tr("Create"));
        create->setEnabled(false);
        form->addRow(buttons);
        connect(id, &QLineEdit::textChanged, &dialog, [create](const QString& text) {
            create->setEnabled(!text.trimmed().isEmpty());
        });
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        id->setFocus();
        if (dialog.exec() != QDialog::Accepted) return;
        course_.create_downhill(id->text().trimmed().toStdString(),
                                {length->currentData().toInt(), grade->value(), selected_mode()});
        track_switched();
    }
    void switch_track(bool create) {
        bool accepted = false;
        if (create) {
            const auto id = QInputDialog::getText(this, tr("New downhill track"),
                tr("New level ID (letters, digits, _ or -):\n"
                   "Start from this saved course. The project will contain game-derived files for private use."),
                QLineEdit::Normal, {}, &accepted);
            if (!accepted) return;
            course_.create_track(id.trimmed().toStdString());
        } else {
            const auto game = course_.current_installation();
            QStringList tracks;
            for (const auto& [key, file] : game.files())
                if (key.starts_with("data/levels/") && key.ends_with("/resource_config.txt"))
                    tracks << QString::fromStdString(key);
            const auto key = QInputDialog::getItem(this, tr("Open track"), tr("Installation and current project"),
                tracks, tracks.indexOf(QString::fromStdString(course_.course())), false, &accepted);
            if (!accepted || key.toStdString() == course_.course()) return;
            CourseProject next(course_.root(), key.toStdString(), course_.project());
            if (!recover(next)) return;
            course_ = std::move(next);
        }
        track_switched();
    }
    void transform() {
        auto* row = properties_->currentItem();
        auto* selected = scene_->currentItem();
        const int previous = properties_->indexOfTopLevelItem(row);
        if (edit_scene_transform(this, course_, index(selected), detail(selected), index(row))) {
            after_change();
            properties_->setCurrentItem(properties_->topLevelItem(previous));
        }
    }
    void browse_assets() {
        course_.validate();
        auto* selected = scene_->currentItem();
        const auto record = browse_course_assets(this, course_, weather_->currentText().toStdString(),
                                                  index(selected) == 0 ? detail(selected) : -1);
        if (record >= 0) {
            search_->clear();
            rebuild(0, record);
        }
    }
    void property_actions() {
        auto* item = properties_->currentItem();
        edit_->setEnabled(index(item) >= 0);
        transform_->setEnabled(index(item) >= 0 && can_edit_scene_transform(record().children.at(index(item))));
        const bool point = detail(item) >= 0;
        insert_->setEnabled(point);
        remove_->setEnabled(point && point_spans(record().children.at(index(item)).value).size() > 2);
    }
    void inspect() {
        const QSignalBlocker guard(properties_);
        properties_->clear();
        auto* selected = scene_->currentItem();
        clone_->setEnabled(index(selected) == 0 && course_.can_clone(detail(selected)));
        if (index(selected) >= 0) {
            const auto& fields = record().children;
            for (std::size_t i = 0; i < fields.size(); ++i) {
                const auto& field = fields[i];
                const auto kind = course_property(field);
                auto add = [&](const QString& label, const QString& value, int point = -1) {
                    auto* row = new QTreeWidgetItem(properties_, QStringList{label, value});
                    if (kind == CourseProperty::read_only) {
                        row->setToolTip(0, tr("Preserved, not editable"));
                        row->setForeground(0, palette().brush(QPalette::Disabled, QPalette::Text));
                    } else row->setData(0, index_role, static_cast<int>(i));
                    row->setData(0, detail_role, point);
                };
                if (kind == CourseProperty::points) {
                    int point = 0;
                    for (auto span : point_spans(field.value)) {
                        add(tr("control_points [%1]").arg(point + 1),
                            bytes(field.value.substr(span.begin, span.end - span.begin)), point);
                        ++point;
                    }
                } else add(bytes(field.name), field.value.empty() ? tr("Nested block") : bytes(field.value).left(512));
            }
        }
        property_actions();
    }
    void change(Action action) {
        auto* row = properties_->currentItem();
        if (index(row) < 0) return;
        const int field_index = index(row), point = detail(row);
        const auto& field = record().children.at(field_index);
        auto value = field.value;
        const auto kind = course_property(field);
        QString prompt = tr("New value");
        if (kind == CourseProperty::triple || point >= 0) prompt = tr("Coordinates or components: {x,y,z}");
        if (kind == CourseProperty::rotation) prompt = tr("Quaternion: {w,{x,y,z}}");
        if (kind == CourseProperty::name) prompt = tr("Name, in double quotes");
        QString input;
        if (action != Action::remove) {
            bool accepted = false;
            input = QInputDialog::getText(this, row->text(0), prompt, QLineEdit::Normal,
                                           point < 0 ? bytes(value) : row->text(1), &accepted).trimmed();
            if (!accepted) return;
            if (QString::fromLatin1(input.toLatin1()) != input) throw std::runtime_error("Enter Latin-1 text");
        }
        const auto replacement = input.toLatin1().toStdString();
        if (point < 0) value = replacement;
        else {
            const auto spans = point_spans(value);
            const auto [begin, end] = spans.at(point);
            if (action != Action::remove) (void)vector3({{"point", replacement, {}}}, "point");
            if (action == Action::edit) value.replace(begin, end - begin, replacement);
            if (action == Action::insert) {
                const auto separator = value.contains("\r\n") ? ",\r\n" : value.contains('\n') ? ",\n" : ",";
                value.insert(end, separator + replacement);
            }
            if (action == Action::remove) {
                if (point) value.erase(spans[point - 1].end, end - spans[point - 1].end);
                else value.erase(begin, spans.at(1).begin - begin);
            }
        }
        auto* item = scene_->currentItem();
        const int previous = properties_->indexOfTopLevelItem(row);
        course_.edit(index(item), detail(item), field_index, std::move(value));
        after_change();
        properties_->setCurrentItem(properties_->topLevelItem(previous + (action == Action::insert)));
    }
    void clone() {
        const auto object = detail(scene_->currentItem());
        const auto* target = course_.clone_target(object);
        const auto prompt = target == find_setting(record().children, "location_offset")
            ? tr("New location_offset: {x,y,z}\nReplaces the offset from the original fence path.")
            : tr("New loc: {x,y,z}");
        bool accepted = false;
        const auto proposed = QInputDialog::getText(this, tr("Place a copy · %1").arg(bytes(record().name)),
            prompt, QLineEdit::Normal, bytes(target->value), &accepted);
        if (!accepted) return;
        course_.clone(object, proposed.trimmed().toStdString());
        search_->clear();
        rebuild(0, static_cast<int>(course_.documents().front().records.size() - 1));
        course_.autosave();
    }
public:
    Studio(QWidget* parent, const fs::path& root, std::string_view course, const fs::path& project)
        : QDialog(parent), course_(root, course, project) {
        setWindowTitle(tr("Boarder Zone Studio[*]"));
        resize(1080, 710);
        auto* layout = new QVBoxLayout(this);
        auto* project_bar = new QHBoxLayout;
        layout->addLayout(project_bar);
        paths_->setReadOnly(true);
        project_bar->addWidget(paths_, 1);
        open_ = button(project_bar, tr("Open track…"), [this] { switch_track(false); });
        create_ = button(project_bar, tr("New track…"), [this] { switch_track(true); });
        from_scratch_ = button(project_bar, tr("From scratch…"), [this] { new_course(); });
        auto* tools = new QHBoxLayout;
        layout->addLayout(tools);
        undo_ = button(tools, tr("Undo"), [this] { course_.undo(); after_change(); }, QKeySequence::Undo);
        redo_ = button(tools, tr("Redo"), [this] { course_.redo(); after_change(); }, QKeySequence::Redo);
        auto* maps = new QHBoxLayout;
        layout->addLayout(maps);
        terrain_ = button(maps, tr("Landscape…"), [this] { edit_map(show_landscape_editor); });
        materials_ = button(maps, tr("Materials…"), [this] { edit_map(edit_materials); });
        routes_ = button(maps, tr("AI routes…"), [this] { edit_map(show_route_editor); });
        assets_ = button(maps, tr("Assets && collisions…"), [this] { browse_assets(); });
        audio_ = button(maps, tr("Surface sounds…"), [this] { edit_map(edit_material_audio); });
        maps->addStretch();
        checks_ = button(maps, tr("Check track…"), [this] {
            show_track_validation(this, course_, weather_->currentText().toStdString());
        });
        tools->addStretch();
        tools->addWidget(new QLabel(tr("Weather"), this));
        tools->addWidget(weather_);
        load_weather();
        button(tools, tr("Validate"), [this] { course_.validate(); update_state(tr("Checked editable fields and source files")); });
        button(tools, tr("Reload"), [this] {
            if (discard()) { course_.reload(); track_switched(); }
        });
        save_ = button(tools, tr("Save"), [this] { course_.save(); update_state(tr("Saved to overlay")); }, QKeySequence::Save);
        auto* split = new QSplitter(this);
        layout->addWidget(split, 1);
        auto* left = new QWidget(split);
        auto* browser = new QVBoxLayout(left);
        browser->setContentsMargins(0, 0, 0, 0);
        search_->setPlaceholderText(tr("Search class, name, # or position"));
        search_->setClearButtonEnabled(true);
        browser->addWidget(search_);
        scene_->setHeaderLabel(tr("Weather and shared objects"));
        scene_->setUniformRowHeights(true);
        browser->addWidget(scene_);
        split->addWidget(left);
        properties_->setHeaderLabels({tr("Property"), tr("Authored value")});
        properties_->setRootIsDecorated(false);
        properties_->setAlternatingRowColors(true);
        properties_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        split->addWidget(properties_);
        split->setSizes({420, 600});
        auto* actions = new QHBoxLayout;
        layout->addLayout(actions);
        clone_ = button(actions, tr("Place a copy…"), [this] { clone(); });
        actions->addStretch();
        transform_ = button(actions, tr("Transform…"), [this] { transform(); });
        edit_ = button(actions, tr("Edit value…"), [this] { change(Action::edit); });
        insert_ = button(actions, tr("Insert point after…"), [this] { change(Action::insert); });
        remove_ = button(actions, tr("Remove point"), [this] { change(Action::remove); });
        auto* bottom = new QHBoxLayout;
        layout->addLayout(bottom);
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);
        bottom->addWidget(status_, 1);
        preview_ = button(bottom, tr("View 3D"), [this] { preview(Preview::scenery); });
        play_ = button(bottom, tr("Play course"), [this] { preview(Preview::ride); }, QKeySequence(Qt::Key_F5));
        record_route_ = button(bottom, tr("Record AI route"), [this] { preview(Preview::record); });
        button(bottom, tr("Close"), [this] { reject(); });
        connect(search_, &QLineEdit::textChanged, this, [this] { filter(); });
        connect(scene_, &QTreeWidget::currentItemChanged, this, [this] { inspect(); });
        connect(properties_, &QTreeWidget::currentItemChanged, this, [this] { property_actions(); });
        connect(properties_, &QTreeWidget::itemActivated, this, [this] { run([this] { change(Action::edit); }); });
        connect(weather_, &QComboBox::currentIndexChanged, this, [this] { rebuild(weather_index(), 0); });
        connect(&viewer_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) { update_state(); report(viewer_.errorString()); }
        });
        connect(&viewer_, &QProcess::finished, this, &Studio::preview_finished);
        rebuild(0, 0);
    }

    void open_project() {
        if (!recover(course_)) return;
        if (course_.dirty()) rebuild(0, 0);
        exec();
    }
};
} // namespace

void show_studio(QWidget* parent, const fs::path& root, std::string_view course, const fs::path& project) {
    Studio(parent, root, course, project).open_project();
}
} // namespace boarder
