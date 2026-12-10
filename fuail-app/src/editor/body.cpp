#include "body.hpp"

#include "editor.hpp"

#include <fuail/core/avatar.hpp>
#include <fuail/core/geometry.hpp>
#include <fuail/core/measure.hpp>
#include <fuail/core/paths.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <fstream>
#include <ios>
#include <limits>
#include <span>
#include <sstream>

namespace fuail::app::editor {

using nlohmann::json;

namespace {

// The built-in body, read once (it is compiled in, so it never changes).
const avatar::BodyModel* builtin_model() {
    static const std::optional<avatar::BodyModel> model = [] {
        std::string reason;
        return avatar::BodyModel::builtin(reason);
    }();
    return model ? &*model : nullptr;
}

std::string with_underscores(std::string_view name) {
    std::string out(name);
    std::replace(out.begin(), out.end(), '-', '_');
    return out;
}

std::vector<float> parameter_values(const avatar::BodyModel& model, const pattern::Body& body) {
    std::vector<float> values = model.default_values();
    for (const auto& [name, value] : body.parameters) {
        if (const std::optional<std::size_t> i = model.find_parameter(name)) {
            values[*i] = static_cast<float>(value);
        }
    }
    return values;
}

std::optional<std::vector<avatar::Mat3>> pose_rotations(const avatar::BodyModel& model,
                                                        pattern::Pose pose) {
    switch (pose) {
    case pattern::Pose::a:
        return std::vector<avatar::Mat3>{}; // the rest pose
    case pattern::Pose::t:
        return model.pose_rotations("t");
    case pattern::Pose::relaxed:
        return model.pose_rotations("relaxed");
    }
    return std::nullopt;
}

Vec3d to_d(avatar::Vec3 v) {
    return {v.x, v.y, v.z};
}

Vec3d sub(Vec3d a, Vec3d b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

Vec3d cross(Vec3d a, Vec3d b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

double length_squared(Vec3d a) {
    return a.x * a.x + a.y * a.y + a.z * a.z;
}

// Area-weighted vertex normals, unit length.
std::vector<Vec3d> vertex_normals(const std::vector<avatar::Vec3>& vertices,
                                  std::span<const std::array<std::uint32_t, 3>> triangles) {
    std::vector<Vec3d> normals(vertices.size());
    for (const auto& t : triangles) {
        const Vec3d a = to_d(vertices[t[0]]);
        const Vec3d n = cross(sub(to_d(vertices[t[1]]), a), sub(to_d(vertices[t[2]]), a));
        for (const std::uint32_t v : t) {
            normals[v] = {normals[v].x + n.x, normals[v].y + n.y, normals[v].z + n.z};
        }
    }
    for (Vec3d& n : normals) {
        const double l = std::sqrt(length_squared(n));
        if (l > 0.0) {
            n = {n.x / l, n.y / l, n.z / l};
        }
    }
    return normals;
}

std::size_t nearest_vertex(const std::vector<avatar::Vec3>& vertices, Vec3d p) {
    std::size_t best = 0;
    double best_d = std::numeric_limits<double>::max();
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const double d = length_squared(sub(to_d(vertices[i]), p));
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

// A rest-pose point moved as its nearest body vertex is skinned.
Vec3d skinned(const avatar::BodyModel& model, std::span<const avatar::SkinTransform> transforms,
              std::size_t vertex, Vec3d p) {
    const std::size_t n = model.influences();
    Vec3d out{};
    for (std::size_t k = 0; k < n; ++k) {
        const float w = model.skin_weights()[vertex * n + k];
        if (w == 0.0F) {
            continue;
        }
        const avatar::SkinTransform& t = transforms[model.skin_joints()[vertex * n + k]];
        const std::array<float, 9>& m = t.rotation.m;
        out.x += w * (m[0] * p.x + m[1] * p.y + m[2] * p.z + t.translation.x);
        out.y += w * (m[3] * p.x + m[4] * p.y + m[5] * p.z + t.translation.y);
        out.z += w * (m[6] * p.x + m[7] * p.y + m[8] * p.z + t.translation.z);
    }
    return out;
}

std::optional<std::string> read_file(const std::string& path) {
    std::ifstream in(to_path(path), std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream text;
    text << in.rdbuf();
    if (in.bad()) {
        return std::nullopt;
    }
    return std::move(text).str();
}

Message file_problem(const char* key, const std::string& path) {
    return Message{key, {{"path", path}}};
}

std::string one_decimal(double mm) {
    return std::format("{:.1f}", mm);
}

} // namespace

std::string parameter_key(std::string_view name) {
    return "app.body.param." + with_underscores(name);
}

std::string measurement_key(std::string_view name) {
    return "app.body.measure." + std::string(name);
}

std::string arrangement_key(std::string_view name) {
    return "app.body.point." + std::string(name);
}

bool overall_parameter(std::string_view name) {
    return !name.starts_with("measure-");
}

std::optional<double> body_parameter_value(const pattern::Body& body, std::string_view name) {
    const avatar::BodyModel* model = builtin_model();
    const std::optional<std::size_t> i = model ? model->find_parameter(name) : std::nullopt;
    if (!i) {
        return std::nullopt;
    }
    const auto found = body.parameters.find(std::string(name));
    return found != body.parameters.end()
               ? found->second
               : static_cast<double>(model->parameters()[*i].default_value);
}

std::optional<double> MeasurementRow::difference_mm() const {
    if (!target_mm) {
        return std::nullopt;
    }
    return achieved_mm - *target_mm;
}

bool MeasurementRow::met() const {
    const std::optional<double> d = difference_mm();
    return !d || std::abs(*d) <= tolerance_mm;
}

const std::vector<MeasurementRow>& BodyMeasures::update(const pattern::Body& body) {
    if (measured_ && *measured_ == body) {
        return rows_;
    }
    measured_ = body;
    rows_.clear();
    const avatar::BodyModel* model = builtin_model();
    if (body.source != pattern::BodySource::builtin || model == nullptr) {
        return rows_;
    }
    const std::optional<avatar::Shape> shape = model->shape(parameter_values(*model, body));
    const std::optional<std::vector<avatar::Mat3>> rotations =
        shape ? pose_rotations(*model, body.pose) : std::nullopt;
    if (!rotations) {
        return rows_;
    }
    const std::optional<std::vector<avatar::Measurement>> measured =
        avatar::measure(*model, *shape);
    if (!measured) {
        return rows_;
    }
    // The tapes are taken on the rest pose; on a posed body each point moves as the body vertex
    // nearest it does.
    std::optional<std::vector<avatar::SkinTransform>> transforms;
    std::vector<avatar::Vec3> posed = shape->vertices;
    if (!rotations->empty()) {
        transforms = model->skin_transforms(*shape, *rotations);
        std::optional<avatar::Posed> p = model->pose(*shape, *rotations);
        if (!transforms || !p) {
            return rows_;
        }
        posed = std::move(p->vertices);
    }
    const std::vector<Vec3d> normals = vertex_normals(posed, model->triangles());
    for (const avatar::Measurement& m : *measured) {
        MeasurementRow row{.name = m.name,
                           .achieved_mm = m.value_mm,
                           .tolerance_mm = avatar::measurement_tolerance_mm(m.name)};
        if (const auto target = body.measurements.find(std::string(m.name));
            target != body.measurements.end()) {
            row.target_mm = target->second;
        }
        row.tape.closed = m.tape.closed;
        for (const avatar::Vec3& rest : m.tape.points) {
            const Vec3d p = to_d(rest);
            const std::size_t v = nearest_vertex(shape->vertices, p);
            row.tape.points.push_back(transforms ? skinned(*model, *transforms, v, p) : p);
            row.tape.normals.push_back(normals[v]);
        }
        rows_.push_back(std::move(row));
    }
    return rows_;
}

std::vector<Message> unmet_messages(const std::vector<MeasurementRow>& rows) {
    std::vector<Message> out;
    for (const MeasurementRow& row : rows) {
        if (!row.met()) {
            out.push_back(Message{"body.fit.unmet." + std::string(row.name),
                                  {{"target", one_decimal(*row.target_mm)},
                                   {"achieved", one_decimal(row.achieved_mm)}}});
        }
    }
    return out;
}

pattern::BodyPreset body_preset(const pattern::Body& body, const std::string& name) {
    pattern::BodyPreset preset{
        .name = name, .parameters = {}, .measurements = body.measurements, .pose = body.pose};
    for (const std::string& p : pattern::body_parameter_names()) {
        if (const std::optional<double> value = body_parameter_value(body, p)) {
            preset.parameters[p] = *value;
        }
    }
    return preset;
}

std::optional<pattern::BodyPreset> read_body_preset(const std::string& path, Message& error) {
    const std::optional<std::string> text = read_file(path);
    if (!text) {
        error = file_problem("app.file.error.read", path);
        return std::nullopt;
    }
    return pattern::from_fubody(*text, error);
}

std::optional<Message> write_body_preset(const std::string& path,
                                         const pattern::BodyPreset& preset) {
    const std::string text = pattern::to_fubody(preset);
    std::ofstream out(to_path(path), std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out) {
        return file_problem("app.file.error.write", path);
    }
    return std::nullopt;
}

std::optional<pattern::SizeChart> read_size_chart_file(const std::string& path, Message& error) {
    const std::optional<std::string> text = read_file(path);
    if (!text) {
        error = file_problem("app.file.error.read", path);
        return std::nullopt;
    }
    return pattern::read_size_chart(*text);
}

// --- the editor's body commands ----------------------------------------------------------------

namespace {

const char* pose_name(pattern::Pose pose) {
    switch (pose) {
    case pattern::Pose::a:
        return "a";
    case pattern::Pose::t:
        return "t";
    case pattern::Pose::relaxed:
        return "relaxed";
    }
    return "a";
}

json numbers(const std::map<std::string, double>& values) {
    json out = json::object();
    for (const auto& [name, value] : values) {
        out[name] = value;
    }
    return out;
}

json point3(const pattern::Point3& p) {
    return json::array({p.x, p.y, p.z});
}

// The last part of a path, as a container entry name may hold it.
std::string entry_file_name(const std::string& path) {
    std::string name = path_text(to_path(path).filename());
    std::erase_if(name, [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u < 0x20 || u == 0x7f || c == '\\' || c == ':' || c == '/';
    });
    return name;
}

} // namespace

bool Editor::set_body_parameter(const std::string& name, double value) {
    return run("body.set_parameters", json{{"parameters", {{name, value}}}}.dump());
}

bool Editor::fit_body(const std::map<std::string, double>& measurements_mm,
                      const std::map<std::string, double>& parameters) {
    json args{{"measurements", numbers(measurements_mm)}};
    if (!parameters.empty()) {
        args["parameters"] = numbers(parameters);
    }
    return run("body.fit", args.dump());
}

bool Editor::set_body_pose(pattern::Pose pose) {
    return run("body.set_pose", json{{"pose", pose_name(pose)}}.dump());
}

bool Editor::use_builtin_body() {
    return run("body.set_parameters", json{{"parameters", json::object()}}.dump());
}

bool Editor::load_body_preset(const pattern::BodyPreset& preset) {
    // Every parameter held at the preset's value, so the fit only stores the preset's
    // measurements as the targets beside them; the pose in the same step, so one undo.
    return run("body.fit", json{{"measurements", numbers(preset.measurements)},
                                {"parameters", numbers(preset.parameters)},
                                {"pose", pose_name(preset.pose)}}
                               .dump());
}

bool Editor::import_body(const std::string& path, double scale) {
    const std::string file_name = entry_file_name(path);
    if (file_name.empty()) {
        status_ = file_problem("app.file.error.read", path);
        return false;
    }
    std::optional<std::string> bytes = read_file(path);
    if (!bytes) {
        status_ = file_problem("app.file.error.read", path);
        return false;
    }
    std::vector<std::uint8_t> data(bytes->begin(), bytes->end());
    // "bodies/<name>", or "bodies/<n>/<name>" when another file already has that name.
    std::string entry = "bodies/" + file_name;
    for (int n = 2; files_.contains(entry) && files_.at(entry) != data; ++n) {
        entry = std::format("bodies/{}/{}", n, file_name);
    }
    const bool added = !files_.contains(entry);
    files_[entry] = std::move(data);
    if (!run("body.import", json{{"file", entry}, {"scale", scale}}.dump())) {
        if (added) {
            files_.erase(entry);
        }
        return false;
    }
    return true;
}

bool Editor::set_body_transform(const pattern::BodyTransform& transform) {
    return run("body.set_transform", json{{"position_mm", point3(transform.position_mm)},
                                          {"rotation_deg", point3(transform.rotation_deg)},
                                          {"scale", transform.scale}}
                                         .dump());
}

pattern::BodyTransform dragged_transform(const pattern::BodyTransform& start, BodyHandle handle,
                                         double amount) {
    pattern::BodyTransform t = start;
    switch (handle) {
    case BodyHandle::left_right:
        t.position_mm.x += amount;
        break;
    case BodyHandle::up_down:
        t.position_mm.y += amount;
        break;
    case BodyHandle::back_front:
        t.position_mm.z += amount;
        break;
    case BodyHandle::turn: {
        constexpr double full = 360.0;
        double y = std::fmod(t.rotation_deg.y + amount, full);
        if (y > 0.5 * full) {
            y -= full;
        } else if (y < -0.5 * full) {
            y += full;
        }
        t.rotation_deg.y = y;
        break;
    }
    }
    return t;
}

std::vector<sim::Vec3f> moved_body(std::span<const sim::Vec3f> placed,
                                   const pattern::BodyTransform& from,
                                   const pattern::BodyTransform& to) {
    constexpr double m_per_mm = 0.001;
    const pattern::Point3& r = from.rotation_deg;
    std::vector<sim::Vec3f> out;
    out.reserve(placed.size());
    for (const sim::Vec3f& p : placed) {
        // Undo `from` (move, then the rotations in reverse, then the scale), then apply `to`.
        pattern::Point3 v{p.x - from.position_mm.x * m_per_mm, p.y - from.position_mm.y * m_per_mm,
                          p.z - from.position_mm.z * m_per_mm};
        v = pattern::rotate_xyz(v, {0.0, 0.0, -r.z});
        v = pattern::rotate_xyz(v, {0.0, -r.y, 0.0});
        v = pattern::rotate_xyz(v, {-r.x, 0.0, 0.0});
        v = {v.x / from.scale, v.y / from.scale, v.z / from.scale};
        const pattern::Point3 w =
            pattern::rotate_xyz({to.scale * v.x, to.scale * v.y, to.scale * v.z}, to.rotation_deg);
        out.push_back({static_cast<float>(w.x + to.position_mm.x * m_per_mm),
                       static_cast<float>(w.y + to.position_mm.y * m_per_mm),
                       static_cast<float>(w.z + to.position_mm.z * m_per_mm)});
    }
    return out;
}

} // namespace fuail::app::editor
