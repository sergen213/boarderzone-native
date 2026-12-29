#include "track_validation.hpp"
#include "course_project.hpp"
#include "halfpipe.hpp"
#include "path_report.hpp"
#include "path_summary.hpp"
#include "race_timing.hpp"
#include "ride_recovery.hpp"
#include "ride_surface.hpp"
#include "trajectory.hpp"
#include "trick_judge.hpp"
#include "world_config.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QPlainTextEdit>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/geometric.hpp>
#include <optional>
#include <stdexcept>

namespace boarder {
namespace {
QString xz(double x, double z) {
    return QString("(%1, %2)").arg(x, 0, 'f', 2).arg(z, 0, 'f', 2);
}

struct Report {
    unsigned errors = 0, warnings = 0;
    QString failures, concerns, details;

    void error(const QString& message) { ++errors; failures += "Error: " + message + '\n'; }
    void warn(const QString& message) { ++warnings; concerns += "Warning: " + message + '\n'; }
    void info(const QString& message) { details += "Info: " + message + '\n'; }

    // Keep a broken resource from hiding problems in the other files.
    void check(const QString& resource, auto inspect) {
        try { inspect(); }
        catch (const std::runtime_error& e) { error(resource + ": " + QString::fromUtf8(e.what())); }
    }
};

bool judged_course(CourseMode mode) {
    return mode == CourseMode::BigAir || mode == CourseMode::Halfpipe;
}

void pipe_walls(Report& report, const Installation& game, const std::string& key, const HeightField& grid) {
    const auto objects = read_settings(game.require(key));
    std::array<glm::vec3, 4> points;
    unsigned count = 0;
    for (const auto& object : objects) {
        if (object.name != "Fixplane_Point") continue;
        if (count < points.size()) {
            const auto position = [&](std::string_view name) { return vector3(object.children, name, glm::vec3(0)); };
            points[count] = position("loc") + position("offset");
        }
        ++count;
    }
    // The ride consumes the first two complete pairs in file order and seeds
    // absent pairs with dummy unit segments. Do not count those as usable lips.
    if ((count & 0xfffeu) < points.size())
        throw std::runtime_error("Place four Fixplane_Point markers in order: two endpoints for each wall.");

    const auto wall = [&](unsigned first) {
        try {
            return PipeWall(points[first], points[first + 1]);
        } catch (const std::runtime_error&) {
            throw std::runtime_error("Fixplane_Point markers " + std::to_string(first + 1) + " and " +
                                     std::to_string(first + 2) + " must have distinct finite X/Z positions.");
        }
    };
    const auto a = wall(0);
    const auto b = wall(2);
    const auto side = [](const PipeWall& line, glm::vec3 point) {
        return glm::dot(glm::dvec3(line.normal), glm::dvec3(point) - glm::dvec3(line.begin));
    };
    const auto straddles = [](double first, double last) {
        return (first <= 0 && last >= 0) || (last <= 0 && first >= 0);
    };
    const auto a0 = side(a, b.begin), a1 = side(a, b.end);
    const auto b0 = side(b, a.begin), b1 = side(b, a.end);
    if (straddles(a0, a1) && straddles(b0, b1))
        throw std::runtime_error("Fixplane_Point pairs touch, cross, or lie on the same line. Place one along each lip.");
    if (a0 + a1 < 0 || b0 + b1 < 0)
        report.warn("Object_Data.txt: Fixplane_Point wall faces away from the pipe. Reverse the endpoints of the outward-facing pair.");

    const auto off_terrain = [&](const PipeWall& lip) {
        return std::min(lip.begin.x, lip.end.x) > grid.columns * double(grid.spacing) ||
               std::min(lip.begin.z, lip.end.z) > grid.rows * double(grid.spacing) ||
               std::max(lip.begin.x, lip.end.x) < 0 || std::max(lip.begin.z, lip.end.z) < 0;
    };
    if (off_terrain(a) || off_terrain(b))
        throw std::runtime_error("A Fixplane_Point wall is outside the ride terrain. Move both wall pairs to the pipe lips.");
}

void check_trick_course(Report& report, const Installation& game, std::string_view course, const HeightField* grid = nullptr) {
    const auto mode = course_mode(course);
    if (!judged_course(mode)) return;
    const auto directory = course_content_directory(course);
    const auto judge = directory + "judge.txt";
    report.check(QString::fromStdString(judge), [&] {
        if (!game.files().contains(judge)) throw std::runtime_error("Add Judge.txt to configure trick scoring.");
        read_trick_judge(game, course);
    });

    const auto& files = game.files();
    bool needs_walls = mode == CourseMode::Halfpipe;
    bool has_weather = false;
    for (auto it = files.lower_bound(directory); it != files.end() && it->first.starts_with(directory); ++it) {
        const auto leaf = std::string_view(it->first).substr(directory.size());
        if (!leaf.ends_with("/level_data.txt") || leaf.find('/') != leaf.rfind('/')) continue;
        has_weather = true;
        report.check(QString::fromStdString(it->first), [&] {
            const bool enabled = halfpipe_level(read_settings(it->second));
            if (mode == CourseMode::Halfpipe && !enabled)
                throw std::runtime_error("Set halfpipe = 1 in the Variable block to enable wall-assisted jumps and scoring.");
            needs_walls |= enabled;
        });
    }
    if (!has_weather)
        report.error(QString::fromStdString(directory) + ": Add a weather directory containing Level_Data.txt.");
    if (needs_walls) {
        const auto object_data = directory + "object_data.txt";
        report.check(QString::fromStdString(object_data), [&] {
            if (grid) pipe_walls(report, game, object_data, *grid);
            else pipe_walls(report, game, object_data, read_terrain(game, course));
        });
    }
}

class TrackChecks {
    Report& report_;
    const Installation& game_;
    const std::string& course_;
    const std::string directory_;
    const CourseMode mode_;
    const HeightField& grid_;
    const RideSurface* surface_;
    std::vector<CourseGate> gates_;
    std::vector<RideSpawn> starts_;
    std::optional<RaceCountdown> countdown_;

    bool outside(double x, double z) const {
        return x < 0 || x > grid_.columns * double(grid_.spacing) || z < 0 || z > grid_.rows * double(grid_.spacing);
    }

    void gates() {
        gates_ = read_course_gates(game_.require(directory_ + "object_data.txt"), grid_);
        std::array<unsigned, course_gate_names.size()> counts{};
        for (const auto& gate : gates_) {
            const auto p = gate.center;
            const auto name = QString::fromLatin1(course_gate_names[gate.stage].data());
            const auto label = QString("%1 #%2 at %3").arg(name).arg(++counts[gate.stage]).arg(xz(p.x, p.z));
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                report_.error(label + ": non-finite gate center");
            else if (outside(p.x, p.z)) report_.warn(label + " is outside the terrain. Check loc and offset.");
            else report_.info(label);
        }
        if (mode_ == CourseMode::Preview) return;
        if (!counts[0]) report_.error("Object_Data.txt: missing Start_Point (not a player spawn).");
        if (!counts[3]) report_.error("Object_Data.txt: missing Finish_Point.");
        if (counts[2] && !counts[1])
            report_.error("Object_Data.txt: Check_Point_2 cannot score without Check_Point_1.");
        if (mode_ == CourseMode::Downhill && !counts[2])
            report_.warn("Object_Data.txt: a full downhill race needs Check_Point_1 and Check_Point_2 for three times.");
        if (counts[0] && counts[3] && (!counts[2] || counts[1]))
            report_.check("Data/General/Object_Classes.txt countdown", [&] { countdown_ = read_race_countdown(game_); });
    }

    bool spawn(const QString& label, glm::vec3 position, glm::vec3 direction) {
        const auto where = [&] { return label + " at " + xz(position.x, position.z); };
        if (!std::isfinite(position.x) || !std::isfinite(position.z)) {
            report_.error(where() + ": non-finite spawn");
            return false;
        }
        if (outside(position.x, position.z)) {
            report_.warn(where() + " is outside the terrain.");
            return false;
        }
        try {
            start_rotation(ride_surface_normal(grid_, position.x, position.z), direction);
            if (surface_) surface_->sample(position.x, position.z);
            return true;
        } catch (const std::runtime_error& e) {
            report_.error(where() + ": " + QString::fromUtf8(e.what()));
            return false;
        }
    }

    void grid() {
        // Network order starts at the solo marker and covers the six CPU race lanes too.
        const auto size = mode_ == CourseMode::Downhill ? 8u : 1u;
        starts_ = read_race_spawns(game_, course_, size, RaceGrid::Network);
        for (std::size_t i = 0; i < starts_.size(); ++i) {
            const auto p = starts_[i].position;
            const auto label = QString("Player_Start_Location slot %1").arg(i + 1);
            spawn(label, p, starts_[i].direction);
            for (std::size_t j = 0; j < i; ++j) {
                const auto other = starts_[j].position;
                if (p.x != other.x || p.z != other.z) continue;
                report_.warn(label + QString(" overlaps slot %1 at %2. Short grids wrap.").arg(j + 1).arg(xz(p.x, p.z)));
                break;
            }
        }
        const auto solo = starts_.front().position;
        report_.info(QString("Solo start %1; checked %2 grid slot(s).").arg(xz(solo.x, solo.z)).arg(size));
    }

    void recovery() {
        const auto count = read_recovery_paths(game_, course_).size();
        if (!count) {
            report_.info("No safety splines. Manual return will use the player start.");
            return;
        }
        // RecoveryPath checks the native search bounds. Probe actual spline positions,
        // not just the control polygon: the first and last knots are clamped.
        const auto objects = read_settings(game_.require(directory_ + "object_data.txt"));
        for (std::size_t i = 0; i < objects.size(); ++i) {
            const auto& fields = objects[i].children;
            if (number(fields, "safety_spline", 0) == 0) continue;
            const GroundSpline spline(vector3_array(fields, "control_points"));
            const auto label = QString("Object_Data #%1 safety spline").arg(i + 1);
            for (float u = -2; u <= spline.end(); u += .5f) {
                if (!spawn(label, spline.sample(u), spline.tangent(u))) break;
            }
        }
        report_.info(QString("Sampled recovery spawns on %1 safety spline(s).").arg(count));
    }

    void scenery(std::string_view weather) {
        const RideObjects scene(game_, grid_, course_, weather);
        std::size_t off_grid = 0;
        for (const auto& object : scene.objects()) {
            const auto p = object.center;
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || !std::isfinite(object.radius)) {
                report_.error("Object_Data.txt: non-finite scenery contact bounds near " + xz(object.origin.x, object.origin.z));
                break;
            }
            if (outside(p.x, p.z)) ++off_grid;
        }
        report_.info(QString("Scenery: %1 collision bodies; %2 centers outside the terrain (allowed).")
                         .arg(scene.objects().size()).arg(off_grid));
    }

    void ai_gates(const QString& name, const std::vector<TrackPoint>& points) {
        // This is a horizontal diagnostic, not a simulation. Unlike a ghost, an AI
        // route has neither elevation nor ticks and normally ends before the finish.
        std::size_t from = 1;
        for (unsigned stage = 0; stage < 3; ++stage) {
            bool present = false, tilted = false;
            auto next = points.size();
            for (const auto& gate : gates_) {
                if (gate.stage != stage) continue;
                present = true;
                if (gate.normal.y != 0) {
                    tilted = true;
                    break;
                }
                const auto at = [&](std::size_t i) { return glm::dvec3(points[i].x, gate.center.y, points[i].z); };
                for (auto i = from; i < next; ++i) {
                    if (!crosses_race_gate(gate, at(i - 1), at(i))) continue;
                    next = i;
                    break;
                }
            }
            if (!present || tilted) continue;
            if (next == points.size()) {
                report_.warn(name + ": no nearby X/Z crossing of " + QString::fromLatin1(course_gate_names[stage].data()) +
                             QString(" in course order after sample %1. Check the AI route.").arg(from - 1));
                return;
            }
            from = next + 1;
        }
    }

    void trajectory(const QString& name, const Trajectory& path, bool ai, bool ghost) {
        const auto& points = path.points;
        if (ai) {
            if (points.size() < 3) throw std::runtime_error("Rival steering needs at least three samples");
            for (std::size_t i = 0; i < path.parameters.size(); ++i)
                if (!std::isfinite(path.parameters[i]))
                    throw std::runtime_error("Non-finite AI parameter at sample " + std::to_string(i));
            ai_gates(name, points);
        }
        const auto first = points.front();
        if (!starts_.empty() && std::ranges::none_of(starts_, [&](const RideSpawn& slot) {
            return std::hypot(double(first.x) - slot.position.x, double(first.z) - slot.position.z) <= 90;
        })) report_.warn(name + ": sample 0 " + xz(first.x, first.z) + " is over 90 units from every start slot.");

        std::size_t off_grid = 0, first_outside = 0;
        bool moved = false;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const auto p = points[i];
            moved |= p.x != first.x || p.z != first.z;
            if (outside(p.x, p.z)) {
                if (!off_grid) first_outside = i;
                ++off_grid;
            }
        }
        if (off_grid) {
            const auto p = points[first_outside];
            report_.warn(name + QString(": %1 sample(s) outside the terrain, first at %2 %3.")
                                    .arg(off_grid).arg(first_outside).arg(xz(p.x, p.z)));
        }
        if (!moved) report_.warn(name + ": no horizontal movement from " + xz(first.x, first.z));
        if (ghost && countdown_) {
            try { ghost_timing(gates_, *countdown_, path); }
            catch (const std::runtime_error& e) { report_.warn(name + ": " + QString::fromUtf8(e.what())); }
        }
    }

    void paths() {
        const auto& files = game_.files();
        const auto ai_dir = directory_ + "ai_paths/";
        const auto replay_dir = directory_ + "replays/";
        std::size_t ai_files = 0, numbered = 0, recordings = 0, samples = 0;
        const auto sample_limit = gates_.empty() ? 4'000'000u : std::min<std::size_t>(4'000'000, 64'000'000 / gates_.size());
        for (bool ai : {true, false}) {
            const auto& prefix = ai ? ai_dir : replay_dir;
            for (auto it = files.lower_bound(prefix); it != files.end() && it->first.starts_with(prefix); ++it) {
                const auto file = std::string_view(it->first).substr(prefix.size());
                if (!file.ends_with(".dat") || file.contains('/')) continue;
                if (ai_files + recordings == 1024) throw std::runtime_error("Stopped after 1,024 course paths");
                const auto name = QString::fromStdString(it->first.substr(directory_.size()));
                if (ai) {
                    ++ai_files;
                    if (!ai_path_digits(file).empty()) ++numbered;
                    else report_.warn(name + ": rivals only select AI_Path_N.dat, starting at 0.");
                } else ++recordings;
                const bool ghost = !ai && file.size() == 12 && file.starts_with("replay_") && file[7] >= '0' && file[7] <= '4';
                report_.check(name, [&] {
                    const auto path = ai ? read_ai_path(it->second) : read_replay_motion(it->second);
                    samples += path.points.size();
                    if (samples <= sample_limit) trajectory(name, path, ai, ghost);
                });
                if (samples > sample_limit)
                    throw std::runtime_error("Stopped at the course path inspection limit");
            }
        }
        // G 10126266 stops at the first absent number. Missing summary rows are legal.
        std::size_t available = 0;
        while (files.contains(ai_dir + "ai_path_" + std::to_string(available) + ".dat")) ++available;
        if (available < numbered)
            report_.warn(QString("Missing AI_Paths/AI_Path_%1.dat. Rivals ignore all later numbers.").arg(available));
        else if (!available && mode_ == CourseMode::Downhill)
            report_.warn("Missing AI_Paths/AI_Path_0.dat. Races with rivals need a route.");
        if (const auto summary = files.find(ai_dir + "summary.lst"); summary != files.end())
            report_.check("AI_Paths/Summary.lst", [&] { read_path_summary(summary->second, available); });
        if (mode_ == CourseMode::Downhill) {
            for (unsigned i = 0; i < 5; ++i)
                if (!files.contains(replay_dir + "replay_" + std::to_string(i) + ".dat"))
                    report_.info(QString("Optional ghost missing: replays/Replay_%1.dat").arg(i));
        }
        if (mode_ != CourseMode::Preview && !files.contains(replay_dir + "guide.dat"))
            report_.info("Optional guide missing: replays/Guide.dat");
        report_.info(QString("%1 AI file(s), %2 replay(s), %3 samples. Sample indices start at 0.")
                         .arg(ai_files).arg(recordings).arg(samples));
        if (ai_files) report_.info("AI routes can stop short of the finish. Their endpoints are not race results.");
    }

public:
    TrackChecks(Report& report, const Installation& game, const std::string& course,
                const HeightField& grid, const RideSurface* surface)
        : report_(report), game_(game), course_(course), directory_(course_content_directory(course)),
          mode_(course_mode(course)), grid_(grid), surface_(surface) {}

    void run(std::string_view weather) {
        report_.info("Terrain X/Z from (0, 0) to " + xz(grid_.columns * double(grid_.spacing), grid_.rows * double(grid_.spacing)));
        check_trick_course(report_, game_, course_, &grid_);
        const auto level = directory_ + std::string(weather) + "/level_data.txt";
        report_.check(QString::fromStdString(level), [&] {
            const auto fields = read_settings(game_.require(level));
            if (!judged_course(mode_)) halfpipe_level(fields);
            for (const auto& entry : fields) {
                const auto ground = text(entry.children, "ground_resource_file", "");
                if (!ground.empty()) game_.require(ground);
            }
        });
        report_.check("Object_Data.txt gates", [&] { gates(); });
        if (mode_ == CourseMode::Preview) report_.info("Preview only. No playable starting grid required.");
        else {
            report_.check("Object_Data.txt starts", [&] { grid(); });
            report_.check("Object_Data.txt recovery", [&] { recovery(); });
        }
        report_.check("Scenery contacts", [&] { scenery(weather); });
        report_.check("AI_Paths and replays", [&] { paths(); });
    }
};
} // namespace

void validate_trick_course(const Installation& game, std::string_view course) {
    Report report;
    check_trick_course(report, game, course);
    if (report.errors)
        throw std::runtime_error("Fix these trick course files before Play:\n" + report.failures.toStdString());
}

void show_track_validation(QWidget* parent, const CourseProject& project, std::string_view weather) {
    Report report;
    const auto& course = project.course();
    report.check(QString::fromStdString(course), [&] {
        const auto game = project.validate();
        std::optional<RideSurface> surface;
        if (course_mode(course) != CourseMode::Preview)
            report.check("Ride surface and materials", [&] { surface.emplace(game, course); });
        // A bad material map need not prevent geometric checks on the terrain.
        if (surface) TrackChecks(report, game, course, surface->terrain(), &*surface).run(weather);
        else TrackChecks(report, game, course, read_terrain(game, course), nullptr).run(weather);
    });

    QDialog dialog(parent);
    dialog.setWindowTitle(QDialog::tr("Track validation"));
    dialog.resize(660, 440);
    auto* layout = new QVBoxLayout(&dialog);
    auto* text = new QPlainTextEdit(&dialog);
    text->setReadOnly(true);
    text->setPlainText(QString("%1 error(s) · %2 warning(s) · %3\n%4\n\n")
                           .arg(report.errors).arg(report.warnings).arg(QString::fromUtf8(weather.data(), weather.size()))
                           .arg(QString::fromStdString(course)) + report.failures + report.concerns + report.details +
                       "\nSaved files only. Play the course to check steering and clearance.");
    layout->addWidget(text, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
}
} // namespace boarder
