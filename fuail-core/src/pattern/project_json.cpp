#include "../fabric/fabric_json.hpp"

#include <fuail/core/project_json.hpp>
#include <fuail/core/property_maps.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace fuail::pattern {

namespace {

using nlohmann::json;

template <typename E>
struct Names;
template <>
struct Names<SegmentKind> {
    static constexpr std::array<std::pair<SegmentKind, const char*>, 2> list{
        {{SegmentKind::line, "line"}, {SegmentKind::cubic, "cubic"}}};
};
template <>
struct Names<PathKind> {
    static constexpr std::array<std::pair<PathKind, const char*>, 5> list{
        {{PathKind::mark, "mark"},
         {PathKind::fold, "fold"},
         {PathKind::pleat, "pleat"},
         {PathKind::placement, "placement"},
         {PathKind::region, "region"}}};
};
template <>
struct Names<PointKind> {
    static constexpr std::array<std::pair<PointKind, const char*>, 2> list{
        {{PointKind::drill, "drill"}, {PointKind::mark, "mark"}}};
};
template <>
struct Names<NotchKind> {
    static constexpr std::array<std::pair<NotchKind, const char*>, 2> list{
        {{NotchKind::slit, "slit"}, {NotchKind::v, "v"}}};
};

template <>
struct Names<BodySource> {
    static constexpr std::array<std::pair<BodySource, const char*>, 2> list{
        {{BodySource::builtin, "default"}, {BodySource::mesh, "mesh"}}};
};
template <>
struct Names<Pose> {
    static constexpr std::array<std::pair<Pose, const char*>, 3> list{
        {{Pose::a, "a"}, {Pose::t, "t"}, {Pose::relaxed, "relaxed"}}};
};
template <>
struct Names<Quality> {
    static constexpr std::array<std::pair<Quality, const char*>, 3> list{
        {{Quality::draft, "draft"}, {Quality::normal, "normal"}, {Quality::fine, "fine"}}};
};
template <>
struct Names<SolverChoice> {
    static constexpr std::array<std::pair<SolverChoice, const char*>, 2> list{
        {{SolverChoice::automatic, "auto"}, {SolverChoice::cpu, "cpu"}}};
};

template <typename E>
const char* name_of(E value) {
    for (const auto& [v, name] : Names<E>::list) {
        if (v == value) {
            return name;
        }
    }
    return "";
}

// --- writing --------------------------------------------------------------------------------

json vec(Vec2 v) {
    return json::array({v.x, v.y});
}

json node_json(const Node& n, bool outline) {
    json j{{"id", n.id.to_string()}, {"p", vec(n.position)}, {"segment", name_of(n.segment)}};
    if (n.segment == SegmentKind::cubic) {
        j["h1"] = vec(n.handle_out);
        j["h2"] = vec(n.handle_in);
    }
    if (outline) {
        j["seam_allowance"] = n.seam_allowance;
    }
    return j;
}

json nodes_json(const std::vector<Node>& nodes, bool outline) {
    json list = json::array();
    for (const Node& n : nodes) {
        list.push_back(node_json(n, outline));
    }
    return list;
}

json piece_json(const Piece& p) {
    json j{{"id", p.id.to_string()},  {"name", p.name},
           {"quantity", p.quantity},  {"outline", nodes_json(p.outline, true)},
           {"holes", json::array()},  {"internals", json::array()},
           {"points", json::array()}, {"notches", json::array()},
           {"darts", json::array()}};
    for (const Hole& h : p.holes) {
        j["holes"].push_back({{"id", h.id.to_string()}, {"nodes", nodes_json(h.nodes, false)}});
    }
    for (const Path& path : p.internals) {
        json internal{{"id", path.id.to_string()},
                      {"kind", name_of(path.kind)},
                      {"closed", path.closed},
                      {"nodes", nodes_json(path.nodes, false)}};
        if (path.fold_angle_deg) {
            internal["fold_angle_deg"] = *path.fold_angle_deg;
        }
        if (path.fold_strength) {
            internal["fold_strength"] = *path.fold_strength;
        }
        j["internals"].push_back(std::move(internal));
    }
    for (const InternalPoint& pt : p.points) {
        j["points"].push_back(
            {{"id", pt.id.to_string()}, {"kind", name_of(pt.kind)}, {"p", vec(pt.position)}});
    }
    for (const Notch& n : p.notches) {
        j["notches"].push_back({{"id", n.id.to_string()},
                                {"edge", n.edge.to_string()},
                                {"fraction", n.fraction},
                                {"kind", name_of(n.kind)}});
    }
    for (const Dart& d : p.darts) {
        j["darts"].push_back({{"id", d.id.to_string()},
                              {"leg_a", d.leg_a.to_string()},
                              {"apex", d.apex.to_string()},
                              {"leg_b", d.leg_b.to_string()}});
    }
    if (p.grainline) {
        j["grainline"] = {{"start", vec(p.grainline->start)}, {"end", vec(p.grainline->end)}};
    }
    if (p.fold_edge) {
        j["fold_edge"] = p.fold_edge->to_string();
    }
    if (p.symmetry) {
        j["symmetry"] = {
            {"partner", p.symmetry->partner.to_string()},
            {"axis", json::array({vec(p.symmetry->axis_start), vec(p.symmetry->axis_end)})}};
    }
    return j;
}

json background_json(const Background& b) {
    return {{"id", b.id.to_string()},
            {"image", b.image},
            {"origin", vec(b.origin)},
            {"mm_per_pixel", b.mm_per_pixel},
            {"rotation_degrees", b.rotation_degrees},
            {"opacity", b.opacity},
            {"locked", b.locked},
            {"visible", b.visible}};
}

json edge_point_json(const EdgePoint& p) {
    return {{"edge", p.edge.to_string()}, {"fraction", p.fraction}};
}

json run_json(const SeamRun& r) {
    return {{"piece", r.piece.to_string()},
            {"from", edge_point_json(r.from)},
            {"to", edge_point_json(r.to)},
            {"reversed", r.reversed}};
}

json seam_json(const Seam& seam) {
    const auto runs = [](const std::vector<SeamRun>& list) {
        json out = json::array();
        for (const SeamRun& r : list) {
            out.push_back(run_json(r));
        }
        return out;
    };
    json j{{"id", seam.id.to_string()},
           {"a", runs(seam.a)},
           {"b", runs(seam.b)},
           {"welded", seam.welded},
           {"stiffness", seam.stiffness}};
    if (seam.fold_angle_deg) {
        j["fold_angle_deg"] = *seam.fold_angle_deg;
    }
    if (seam.fold_strength) {
        j["fold_strength"] = *seam.fold_strength;
    }
    return j;
}

json elastic_json(const Elastic& e) {
    return {{"id", e.id.to_string()},
            {"run", run_json(e.run)},
            {"ratio", e.ratio},
            {"strength_n", e.strength_n}};
}

json map_json(const PropertyMap& m) {
    return {{"piece", m.piece.to_string()},           {"channel", fabric::channel_name(m.channel)},
            {"image", fabric::map_image_name(m)},     {"origin", vec(m.origin)},
            {"rotation_degrees", m.rotation_degrees}, {"mirrored", m.mirrored},
            {"mm_per_texel", m.mm_per_texel}};
}

json interfacing_json(const Interfacing& f) {
    json j{{"id", f.id.to_string()}, {"piece", f.piece.to_string()}, {"name", f.name}};
    if (f.region) {
        j["region"] = f.region->to_string();
    }
    for (const fabric::InterfacingField& field : fabric::interfacing_fields()) {
        j[field.key] = f.values.*field.value;
    }
    return j;
}

json print_json(const Print& p) {
    return {{"piece", p.piece.to_string()},
            {"offset_mm", vec(p.offset_mm)},
            {"rotation_degrees", p.rotation_degrees},
            {"scale", p.scale}};
}

json fabric_entry_json(const ProjectFabric& f) {
    json j = fabric::detail::to_json(f.fabric, true);
    j["id"] = f.id.to_string();
    return j;
}

json point3(Point3 v) {
    return json::array({v.x, v.y, v.z});
}

json cloth_point_json(const ClothPoint& p) {
    return {{"piece", p.piece.to_string()}, {"point_mm", vec(p.point_mm)}};
}

json pin_json(const Pin& pin) {
    json j{{"id", pin.id.to_string()}, {"at", cloth_point_json(pin.at)}};
    if (pin.world_mm) {
        j["world_mm"] = point3(*pin.world_mm);
    }
    return j;
}

json tack_json(const Tack& tack) {
    json b = std::holds_alternative<ClothPoint>(tack.b)
                 ? cloth_point_json(std::get<ClothPoint>(tack.b))
                 : json{{"body_mm", point3(std::get<BodyPoint>(tack.b).body_mm)}};
    return {{"id", tack.id.to_string()}, {"a", cloth_point_json(tack.a)}, {"b", std::move(b)}};
}

json numbers_json(const std::map<std::string, double>& values) {
    json out = json::object();
    for (const auto& [name, value] : values) {
        out[name] = value;
    }
    return out;
}

json body_json(const Body& body) {
    json j{{"source", name_of(body.source)}};
    if (body.source == BodySource::builtin) {
        j["parameters"] = numbers_json(body.parameters);
        if (!body.measurements.empty()) {
            j["measurements"] = numbers_json(body.measurements);
        }
        j["pose"] = name_of(body.pose);
        return j;
    }
    j["file"] = body.file;
    j["scale"] = body.scale;
    if (body.transform) {
        j["transform"] = {{"position_mm", point3(body.transform->position_mm)},
                          {"rotation_deg", point3(body.transform->rotation_deg)},
                          {"scale", body.transform->scale}};
    }
    return j;
}

json scene_json(const Scene& scene) {
    json placements = json::array();
    for (const Placement& p : scene.placements) {
        json j{{"piece", p.piece.to_string()},
               {"position_mm", point3(p.position_mm)},
               {"rotation_deg", point3(p.rotation_deg)},
               {"layer", p.layer}};
        if (p.wrap_radius_mm) {
            j["wrap_radius_mm"] = *p.wrap_radius_mm;
        }
        if (p.bend) {
            j["bend"] = {{"height_mm", p.bend->height_mm}, {"radius_mm", p.bend->radius_mm}};
        }
        if (p.arrangement) {
            j["arrangement"] = *p.arrangement;
        }
        placements.push_back(std::move(j));
    }
    json body = body_json(scene.body);
    const SimulationOverrides& o = scene.simulation.overrides;
    json overrides = json::object();
    const auto put = [&overrides](const char* key, const auto& value) {
        if (value) {
            overrides[key] = *value;
        }
    };
    put("particle_distance_mm", o.particle_distance_mm);
    put("substeps", o.substeps);
    put("iterations", o.iterations);
    put("gravity_m_s2", o.gravity_m_s2);
    put("air_damping", o.air_damping);
    put("global_damping", o.global_damping);
    json frozen = json::array();
    for (const Uuid& id : scene.frozen) {
        frozen.push_back(id.to_string());
    }
    return {{"placements", std::move(placements)},
            {"body", std::move(body)},
            {"simulation",
             {{"quality", name_of(scene.simulation.quality)},
              {"solver", name_of(scene.simulation.solver)},
              {"overrides", std::move(overrides)}}},
            {"frozen", std::move(frozen)}};
}

json motion_json(const Movement& motion) {
    json recordings = json::array();
    for (const Recording& r : motion.recordings) {
        json bones = json::object();
        for (const auto& [part, bone] : r.bones) {
            bones[part] = bone;
        }
        recordings.push_back({{"id", r.id.to_string()},
                              {"name", r.name},
                              {"file", r.file},
                              {"bones", std::move(bones)}});
    }
    json steps = json::array();
    for (const MotionStep& s : motion.steps) {
        json j{{"id", s.id.to_string()}, {"seconds", s.seconds}};
        if (s.recording) {
            j["recording"] = s.recording->to_string();
            j["from_s"] = s.from_s;
            j["repeats"] = s.repeats;
        } else {
            j["clip"] = s.clip;
        }
        steps.push_back(std::move(j));
    }
    return {{"recordings", std::move(recordings)},
            {"steps", std::move(steps)},
            {"fade_s", motion.fade_s},
            {"fps", motion.fps}};
}

// --- reading --------------------------------------------------------------------------------

// Reads fields with type checks. The first problem is kept in `error` and later reads return
// defaults, so callers check ok() once at the end.
class Reader {
public:
    Message error;
    int version = project_schema; // of the file being read: each schema has only its own keys

    [[nodiscard]] bool ok() const { return error.empty(); }

    void fail(const char* key, const std::string& path) {
        if (ok()) {
            error = Message{key, {{"path", path}}};
        }
    }

    // `j` must be an object with exactly these keys, minus any listed as optional and absent.
    bool keys(const json& j, const std::string& path, std::initializer_list<const char*> required,
              std::initializer_list<const char*> optional = {}) {
        if (!j.is_object()) {
            fail("project.error.wrong_type", path);
            return false;
        }
        for (const char* key : required) {
            if (!j.contains(key)) {
                fail("project.error.missing", std::string(path).append(".").append(key));
                return false;
            }
        }
        for (const auto& [key, value] : j.items()) {
            const auto known = [&key](std::initializer_list<const char*> list) {
                return std::any_of(list.begin(), list.end(),
                                   [&key](const char* k) { return key == k; });
            };
            if (!known(required) && !known(optional)) {
                fail("project.error.unknown_field", std::string(path).append(".").append(key));
                return false;
            }
        }
        return true;
    }

    double number(const json& j, const std::string& path) {
        if (!j.is_number()) {
            fail("project.error.wrong_type", path);
            return 0.0;
        }
        return j.get<double>();
    }
    int integer(const json& j, const std::string& path) {
        if (!j.is_number_integer()) {
            fail("project.error.wrong_type", path);
            return 0;
        }
        const auto value = j.get<std::int64_t>();
        if (value < -1'000'000'000 || value > 1'000'000'000) {
            fail("project.error.bad_value", path);
            return 0;
        }
        return static_cast<int>(value);
    }
    bool boolean(const json& j, const std::string& path) {
        if (!j.is_boolean()) {
            fail("project.error.wrong_type", path);
            return false;
        }
        return j.get<bool>();
    }
    std::string text(const json& j, const std::string& path) {
        if (!j.is_string()) {
            fail("project.error.wrong_type", path);
            return {};
        }
        return j.get<std::string>();
    }
    Uuid uuid(const json& j, const std::string& path) {
        const std::optional<Uuid> id = Uuid::parse(text(j, path));
        if (!id) {
            fail("project.error.bad_value", path);
            return {};
        }
        return *id;
    }
    Vec2 vec2(const json& j, const std::string& path) {
        if (!j.is_array() || j.size() != 2) {
            fail("project.error.wrong_type", path);
            return {};
        }
        return {number(j[0], path + "[0]"), number(j[1], path + "[1]")};
    }
    template <typename E>
    E name(const json& j, const std::string& path) {
        const std::string value = text(j, path);
        for (const auto& [v, n] : Names<E>::list) {
            if (value == n) {
                return v;
            }
        }
        fail("project.error.bad_value", path);
        return Names<E>::list[0].first;
    }
    const json* array(const json& j, const std::string& path) {
        if (!j.is_array()) {
            fail("project.error.wrong_type", path);
            return nullptr;
        }
        return &j;
    }

    Point3 point3(const json& j, const std::string& path) {
        if (!j.is_array() || j.size() != 3) {
            fail("project.error.wrong_type", path);
            return {};
        }
        return {number(j[0], path + "[0]"), number(j[1], path + "[1]"), number(j[2], path + "[2]")};
    }

    ClothPoint cloth_point(const json& j, const std::string& path) {
        ClothPoint p;
        if (keys(j, path, {"piece", "point_mm"})) {
            p.piece = uuid(j["piece"], path + ".piece");
            p.point_mm = vec2(j["point_mm"], path + ".point_mm");
        }
        return p;
    }

    Pin pin(const json& j, const std::string& path) {
        Pin p;
        if (keys(j, path, {"id", "at"}, {"world_mm"})) {
            p.id = uuid(j["id"], path + ".id");
            p.at = cloth_point(j["at"], path + ".at");
            if (j.contains("world_mm")) {
                p.world_mm = point3(j["world_mm"], path + ".world_mm");
            }
        }
        return p;
    }

    Tack tack(const json& j, const std::string& path) {
        Tack t;
        if (keys(j, path, {"id", "a", "b"})) {
            t.id = uuid(j["id"], path + ".id");
            t.a = cloth_point(j["a"], path + ".a");
            const json& b = j["b"];
            const std::string at = path + ".b";
            // A body point has `body_mm`; anything else is read as a cloth point.
            if (b.is_object() && b.contains("body_mm")) {
                if (keys(b, at, {"body_mm"})) {
                    t.b = BodyPoint{point3(b["body_mm"], at + ".body_mm")};
                }
            } else {
                t.b = cloth_point(b, at);
            }
        }
        return t;
    }

    std::optional<double> optional_number(const json& j, const char* key, const std::string& path) {
        if (!j.contains(key)) {
            return std::nullopt;
        }
        return number(j[key], std::string(path).append(".").append(key));
    }
    std::optional<int> optional_integer(const json& j, const char* key, const std::string& path) {
        if (!j.contains(key)) {
            return std::nullopt;
        }
        return integer(j[key], std::string(path).append(".").append(key));
    }

    std::map<std::string, double> numbers(const json& j, const std::string& path) {
        std::map<std::string, double> out;
        if (!j.is_object()) {
            fail("project.error.wrong_type", path);
            return out;
        }
        for (const auto& [name, value] : j.items()) {
            out[name] = number(value, std::string(path).append(".").append(name));
        }
        return out;
    }

    Placement placement(const json& p, const std::string& at) {
        Placement out;
        const bool read = version >= 4 ? keys(p, at, {"piece", "position_mm", "rotation_deg"},
                                              {"wrap_radius_mm", "bend", "arrangement", "layer"})
                                       : keys(p, at, {"piece", "position_mm", "rotation_deg"},
                                              {"wrap_radius_mm"});
        if (read) {
            out.piece = uuid(p["piece"], at + ".piece");
            out.position_mm = point3(p["position_mm"], at + ".position_mm");
            out.rotation_deg = point3(p["rotation_deg"], at + ".rotation_deg");
            out.wrap_radius_mm = optional_number(p, "wrap_radius_mm", at);
            if (p.contains("bend")) {
                const json& b = p["bend"];
                const std::string b_at = at + ".bend";
                if (keys(b, b_at, {"height_mm", "radius_mm"})) {
                    out.bend = Bend{number(b["height_mm"], b_at + ".height_mm"),
                                    number(b["radius_mm"], b_at + ".radius_mm")};
                }
            }
            if (p.contains("arrangement")) {
                out.arrangement = text(p["arrangement"], at + ".arrangement");
            }
            out.layer = optional_integer(p, "layer", at).value_or(0);
        }
        return out;
    }

    // Schema 3 bodies had no parameters, measurements, pose or transform.
    Body body(const json& j, const std::string& at) {
        Body b;
        if (j.is_object() && j.contains("source")) {
            b.source = name<BodySource>(j["source"], at + ".source");
        }
        if (b.source == BodySource::mesh) {
            const bool read = version >= 4 ? keys(j, at, {"source", "file", "scale"}, {"transform"})
                                           : keys(j, at, {"source", "file", "scale"});
            if (!read) {
                return b;
            }
            b.file = text(j["file"], at + ".file");
            b.scale = number(j["scale"], at + ".scale");
            if (j.contains("transform")) {
                const json& t = j["transform"];
                const std::string t_at = at + ".transform";
                if (keys(t, t_at, {"position_mm", "rotation_deg", "scale"})) {
                    b.transform = BodyTransform{point3(t["position_mm"], t_at + ".position_mm"),
                                                point3(t["rotation_deg"], t_at + ".rotation_deg"),
                                                number(t["scale"], t_at + ".scale")};
                }
            }
        } else if (version < 4) {
            keys(j, at, {"source"});
        } else if (keys(j, at, {"source", "parameters", "pose"}, {"measurements"})) {
            b.parameters = numbers(j["parameters"], at + ".parameters");
            if (j.contains("measurements")) {
                b.measurements = numbers(j["measurements"], at + ".measurements");
            }
            b.pose = name<Pose>(j["pose"], at + ".pose");
        }
        return b;
    }

    Scene scene(const json& j, const std::string& path) {
        Scene s;
        if (!keys(j, path, {"placements", "body", "simulation", "frozen"})) {
            return s;
        }
        each(j["placements"], path + ".placements", [&](const json& p, const std::string& at) {
            s.placements.push_back(placement(p, at));
        });
        s.body = body(j["body"], path + ".body");
        const json& sim = j["simulation"];
        const std::string sim_at = path + ".simulation";
        if (keys(sim, sim_at, {"quality", "solver", "overrides"})) {
            s.simulation.quality = name<Quality>(sim["quality"], sim_at + ".quality");
            s.simulation.solver = name<SolverChoice>(sim["solver"], sim_at + ".solver");
            const json& o = sim["overrides"];
            const std::string o_at = sim_at + ".overrides";
            if (keys(o, o_at, {},
                     {"particle_distance_mm", "substeps", "iterations", "gravity_m_s2",
                      "air_damping", "global_damping"})) {
                SimulationOverrides& out = s.simulation.overrides;
                out.particle_distance_mm = optional_number(o, "particle_distance_mm", o_at);
                out.substeps = optional_integer(o, "substeps", o_at);
                out.iterations = optional_integer(o, "iterations", o_at);
                out.gravity_m_s2 = optional_number(o, "gravity_m_s2", o_at);
                out.air_damping = optional_number(o, "air_damping", o_at);
                out.global_damping = optional_number(o, "global_damping", o_at);
            }
        }
        each(j["frozen"], path + ".frozen",
             [&](const json& id, const std::string& at) { s.frozen.push_back(uuid(id, at)); });
        return s;
    }

    Movement motion(const json& j, const std::string& path) {
        Movement m;
        if (!keys(j, path, {"recordings", "steps", "fade_s", "fps"})) {
            return m;
        }
        each(j["recordings"], path + ".recordings", [&](const json& r, const std::string& at) {
            if (!keys(r, at, {"id", "name", "file", "bones"})) {
                return;
            }
            Recording recording{uuid(r["id"], at + ".id"),
                                text(r["name"], at + ".name"),
                                text(r["file"], at + ".file"),
                                {}};
            if (!r["bones"].is_object()) {
                fail("project.error.wrong_type", at + ".bones");
                return;
            }
            for (const auto& [part, bone] : r["bones"].items()) {
                recording.bones[part] = text(bone, std::string(at).append(".bones.").append(part));
            }
            m.recordings.push_back(std::move(recording));
        });
        each(j["steps"], path + ".steps", [&](const json& s, const std::string& at) {
            MotionStep step;
            if (s.is_object() && s.contains("recording")) {
                if (keys(s, at, {"id", "recording", "from_s", "repeats", "seconds"})) {
                    step.recording = uuid(s["recording"], at + ".recording");
                    step.from_s = number(s["from_s"], at + ".from_s");
                    step.repeats = boolean(s["repeats"], at + ".repeats");
                }
            } else if (keys(s, at, {"id", "clip", "seconds"})) {
                step.clip = text(s["clip"], at + ".clip");
            }
            if (ok()) {
                step.id = uuid(s["id"], at + ".id");
                step.seconds = number(s["seconds"], at + ".seconds");
            }
            m.steps.push_back(std::move(step));
        });
        m.fade_s = number(j["fade_s"], path + ".fade_s");
        m.fps = integer(j["fps"], path + ".fps");
        return m;
    }

    Node node(const json& j, const std::string& path, bool outline) {
        Node n;
        if (outline) {
            if (!keys(j, path, {"id", "p", "segment", "seam_allowance"}, {"h1", "h2"})) {
                return n;
            }
            n.seam_allowance = number(j["seam_allowance"], path + ".seam_allowance");
        } else if (!keys(j, path, {"id", "p", "segment"}, {"h1", "h2"})) {
            return n;
        }
        n.id = uuid(j["id"], path + ".id");
        n.position = vec2(j["p"], path + ".p");
        n.segment = name<SegmentKind>(j["segment"], path + ".segment");
        const bool cubic = n.segment == SegmentKind::cubic;
        if (cubic != j.contains("h1") || cubic != j.contains("h2")) {
            fail("project.error.bad_value", path); // handles exactly when the segment is cubic
            return n;
        }
        if (cubic) {
            n.handle_out = vec2(j["h1"], path + ".h1");
            n.handle_in = vec2(j["h2"], path + ".h2");
        }
        return n;
    }
    std::vector<Node> nodes(const json& j, const std::string& path, bool outline) {
        std::vector<Node> list;
        if (array(j, path) != nullptr) {
            for (std::size_t i = 0; i < j.size() && ok(); ++i) {
                list.push_back(node(j[i], path + "[" + std::to_string(i) + "]", outline));
            }
        }
        return list;
    }

    // Calls `each(element, path)` for every element of the array `j`.
    template <typename F>
    void each(const json& j, const std::string& path, F&& each_element) {
        if (array(j, path) == nullptr) {
            return;
        }
        for (std::size_t i = 0; i < j.size() && ok(); ++i) {
            each_element(j[i], path + "[" + std::to_string(i) + "]");
        }
    }

    Piece piece(const json& j, const std::string& path) {
        Piece p;
        if (!keys(j, path,
                  {"id", "name", "quantity", "outline", "holes", "internals", "points", "notches",
                   "darts"},
                  {"grainline", "fold_edge", "symmetry"})) {
            return p;
        }
        p.id = uuid(j["id"], path + ".id");
        p.name = text(j["name"], path + ".name");
        p.quantity = integer(j["quantity"], path + ".quantity");
        p.outline = nodes(j["outline"], path + ".outline", true);
        each(j["holes"], path + ".holes", [&](const json& h, const std::string& at) {
            if (keys(h, at, {"id", "nodes"})) {
                p.holes.push_back(
                    {uuid(h["id"], at + ".id"), nodes(h["nodes"], at + ".nodes", false)});
            }
        });
        each(j["internals"], path + ".internals", [&](const json& h, const std::string& at) {
            const bool read = version >= 4 ? keys(h, at, {"id", "kind", "closed", "nodes"},
                                                  {"fold_angle_deg", "fold_strength"})
                                           : keys(h, at, {"id", "kind", "closed", "nodes"});
            if (read) {
                p.internals.push_back(
                    {uuid(h["id"], at + ".id"), name<PathKind>(h["kind"], at + ".kind"),
                     boolean(h["closed"], at + ".closed"), nodes(h["nodes"], at + ".nodes", false),
                     optional_number(h, "fold_angle_deg", at),
                     optional_number(h, "fold_strength", at)});
            }
        });
        each(j["points"], path + ".points", [&](const json& h, const std::string& at) {
            if (keys(h, at, {"id", "kind", "p"})) {
                p.points.push_back({uuid(h["id"], at + ".id"), vec2(h["p"], at + ".p"),
                                    name<PointKind>(h["kind"], at + ".kind")});
            }
        });
        each(j["notches"], path + ".notches", [&](const json& h, const std::string& at) {
            if (keys(h, at, {"id", "edge", "fraction", "kind"})) {
                p.notches.push_back({uuid(h["id"], at + ".id"), uuid(h["edge"], at + ".edge"),
                                     number(h["fraction"], at + ".fraction"),
                                     name<NotchKind>(h["kind"], at + ".kind")});
            }
        });
        each(j["darts"], path + ".darts", [&](const json& h, const std::string& at) {
            if (keys(h, at, {"id", "leg_a", "apex", "leg_b"})) {
                p.darts.push_back({uuid(h["id"], at + ".id"), uuid(h["leg_a"], at + ".leg_a"),
                                   uuid(h["apex"], at + ".apex"), uuid(h["leg_b"], at + ".leg_b")});
            }
        });
        if (j.contains("grainline")) {
            const json& g = j["grainline"];
            const std::string at = path + ".grainline";
            if (keys(g, at, {"start", "end"})) {
                p.grainline =
                    Grainline{vec2(g["start"], at + ".start"), vec2(g["end"], at + ".end")};
            }
        }
        if (j.contains("fold_edge")) {
            p.fold_edge = uuid(j["fold_edge"], path + ".fold_edge");
        }
        if (j.contains("symmetry")) {
            const json& s = j["symmetry"];
            const std::string at = path + ".symmetry";
            if (keys(s, at, {"partner", "axis"})) {
                Symmetry sym;
                sym.partner = uuid(s["partner"], at + ".partner");
                if (!s["axis"].is_array() || s["axis"].size() != 2) {
                    fail("project.error.wrong_type", at + ".axis");
                } else {
                    sym.axis_start = vec2(s["axis"][0], at + ".axis[0]");
                    sym.axis_end = vec2(s["axis"][1], at + ".axis[1]");
                }
                p.symmetry = sym;
            }
        }
        return p;
    }

    Background background(const json& j, const std::string& path) {
        Background b;
        if (!keys(j, path,
                  {"id", "image", "origin", "mm_per_pixel", "rotation_degrees", "opacity", "locked",
                   "visible"})) {
            return b;
        }
        b.id = uuid(j["id"], path + ".id");
        b.image = text(j["image"], path + ".image");
        b.origin = vec2(j["origin"], path + ".origin");
        b.mm_per_pixel = number(j["mm_per_pixel"], path + ".mm_per_pixel");
        b.rotation_degrees = number(j["rotation_degrees"], path + ".rotation_degrees");
        b.opacity = number(j["opacity"], path + ".opacity");
        b.locked = boolean(j["locked"], path + ".locked");
        b.visible = boolean(j["visible"], path + ".visible");
        return b;
    }

    EdgePoint edge_point(const json& j, const std::string& path) {
        EdgePoint p;
        if (keys(j, path, {"edge", "fraction"})) {
            p.edge = uuid(j["edge"], path + ".edge");
            p.fraction = number(j["fraction"], path + ".fraction");
        }
        return p;
    }

    SeamRun run(const json& r, const std::string& at) {
        SeamRun out;
        if (keys(r, at, {"piece", "from", "to", "reversed"})) {
            out = {uuid(r["piece"], at + ".piece"), edge_point(r["from"], at + ".from"),
                   edge_point(r["to"], at + ".to"), boolean(r["reversed"], at + ".reversed")};
        }
        return out;
    }

    // Schema 2 seams have no `welded`: they read as not welded. Schema 3 seams have no stiffness
    // or fold: they read with stiffness 1 and no fold.
    Seam seam(const json& j, const std::string& path) {
        Seam s;
        const bool read = version >= 4   ? keys(j, path, {"id", "a", "b", "welded"},
                                                {"stiffness", "fold_angle_deg", "fold_strength"})
                          : version == 3 ? keys(j, path, {"id", "a", "b", "welded"})
                                         : keys(j, path, {"id", "a", "b"});
        if (!read) {
            return s;
        }
        s.id = uuid(j["id"], path + ".id");
        if (version >= 3) {
            s.welded = boolean(j["welded"], path + ".welded");
        }
        s.stiffness = optional_number(j, "stiffness", path).value_or(1.0);
        s.fold_angle_deg = optional_number(j, "fold_angle_deg", path);
        s.fold_strength = optional_number(j, "fold_strength", path);
        for (const auto& [name, side] : {std::pair{"a", &s.a}, std::pair{"b", &s.b}}) {
            each(j[name], std::string(path).append(".").append(name),
                 [&](const json& r, const std::string& at) { side->push_back(run(r, at)); });
        }
        return s;
    }

    PropertyMap map(const json& j, const std::string& path) {
        PropertyMap m;
        if (keys(j, path,
                 {"piece", "channel", "image", "origin", "rotation_degrees", "mirrored",
                  "mm_per_texel"})) {
            m.piece = uuid(j["piece"], path + ".piece");
            const std::optional<Channel> channel =
                fabric::channel_of(text(j["channel"], path + ".channel"));
            if (!channel) {
                fail("project.error.bad_value", path + ".channel");
                return m;
            }
            m.channel = *channel;
            // The name follows from the piece and channel; it is written so the file explains
            // itself.
            if (text(j["image"], path + ".image") != fabric::map_image_name(m)) {
                fail("project.error.bad_value", path + ".image");
            }
            m.origin = vec2(j["origin"], path + ".origin");
            m.rotation_degrees = number(j["rotation_degrees"], path + ".rotation_degrees");
            m.mirrored = boolean(j["mirrored"], path + ".mirrored");
            m.mm_per_texel = number(j["mm_per_texel"], path + ".mm_per_texel");
        }
        return m;
    }

    Interfacing interfacing(const json& j, const std::string& path) {
        Interfacing f;
        if (keys(j, path,
                 {"id", "piece", "name", "stretch_warp", "stretch_weft", "shear", "bending_warp",
                  "bending_weft", "added_g_m2", "added_mm"},
                 {"region"})) {
            f.id = uuid(j["id"], path + ".id");
            f.piece = uuid(j["piece"], path + ".piece");
            f.name = text(j["name"], path + ".name");
            if (j.contains("region")) {
                f.region = uuid(j["region"], path + ".region");
            }
            for (const fabric::InterfacingField& field : fabric::interfacing_fields()) {
                f.values.*field.value = number(j[field.key], path + "." + field.key);
            }
        }
        return f;
    }

    Elastic elastic(const json& j, const std::string& path) {
        Elastic e;
        if (keys(j, path, {"id", "run", "ratio"}, {"strength_n"})) {
            e.id = uuid(j["id"], path + ".id");
            e.run = run(j["run"], path + ".run");
            e.ratio = number(j["ratio"], path + ".ratio");
            e.strength_n = optional_number(j, "strength_n", path).value_or(e.strength_n);
        }
        return e;
    }

    Print print(const json& j, const std::string& path) {
        Print p;
        if (keys(j, path, {"piece", "offset_mm", "rotation_degrees", "scale"})) {
            p.piece = uuid(j["piece"], path + ".piece");
            p.offset_mm = vec2(j["offset_mm"], path + ".offset_mm");
            p.rotation_degrees = number(j["rotation_degrees"], path + ".rotation_degrees");
            p.scale = number(j["scale"], path + ".scale");
        }
        return p;
    }

    ProjectFabric fabric_entry(const json& j, const std::string& path) {
        ProjectFabric f;
        if (!j.is_object() || !j.contains("id")) {
            fail(j.is_object() ? "project.error.missing" : "project.error.wrong_type",
                 j.is_object() ? path + ".id" : path);
            return f;
        }
        f.id = uuid(j["id"], path + ".id");
        if (ok()) {
            std::optional<fabric::Fabric> read =
                fabric::detail::from_json(j, "project", path, {"id"}, version < 5, true, error);
            if (read) {
                f.fabric = std::move(*read);
            }
        }
        return f;
    }

    std::map<Uuid, Uuid> assignments(const json& j, const std::string& path) {
        std::map<Uuid, Uuid> out;
        if (!j.is_object()) {
            fail("project.error.wrong_type", path);
            return out;
        }
        for (const auto& [piece, fabric] : j.items()) {
            const std::string at = std::string(path).append(".").append(piece);
            const std::optional<Uuid> id = Uuid::parse(piece);
            if (!id) {
                fail("project.error.bad_value", at);
                return out;
            }
            out[*id] = uuid(fabric, at);
        }
        return out;
    }
};

// Schema 4 puts the built-in body's origin on the floor (ADR 0006): body-frame y values move up.
void migrate_body_frame(Project& project) {
    for (Placement& p : project.scene.placements) {
        p.position_mm.y += schema3_body_floor_mm;
    }
    for (Pin& pin : project.pins) {
        if (pin.world_mm) {
            pin.world_mm->y += schema3_body_floor_mm;
        }
    }
    for (Tack& tack : project.tacks) {
        if (auto* body = std::get_if<BodyPoint>(&tack.b)) {
            body->body_mm.y += schema3_body_floor_mm;
        }
    }
}

} // namespace

std::string to_json(const Project& project) {
    json pieces = json::array();
    for (const Piece& p : project.pieces) {
        pieces.push_back(piece_json(p));
    }
    json backgrounds = json::array();
    for (const Background& b : project.backgrounds) {
        backgrounds.push_back(background_json(b));
    }
    json seams = json::array();
    for (const Seam& seam : project.seams) {
        seams.push_back(seam_json(seam));
    }
    json fabrics = json::array();
    for (const ProjectFabric& f : project.fabrics) {
        fabrics.push_back(fabric_entry_json(f));
    }
    json assignments = json::object();
    for (const auto& [piece, fabric] : project.assignments) {
        assignments[piece.to_string()] = fabric.to_string();
    }
    json pins = json::array();
    for (const Pin& pin : project.pins) {
        pins.push_back(pin_json(pin));
    }
    json tacks = json::array();
    for (const Tack& tack : project.tacks) {
        tacks.push_back(tack_json(tack));
    }
    json elastics = json::array();
    for (const Elastic& e : project.elastics) {
        elastics.push_back(elastic_json(e));
    }
    json maps = json::array();
    for (const PropertyMap& m : project.maps) {
        maps.push_back(map_json(m));
    }
    json interfacing = json::array();
    for (const Interfacing& f : project.interfacing) {
        interfacing.push_back(interfacing_json(f));
    }
    json prints = json::array();
    for (const Print& p : project.prints) {
        prints.push_back(print_json(p));
    }
    const json root{{"schema", project_schema},
                    {"units", "mm"},
                    {"pieces", std::move(pieces)},
                    {"backgrounds", std::move(backgrounds)},
                    {"seams", std::move(seams)},
                    {"fabrics", std::move(fabrics)},
                    {"assignments", std::move(assignments)},
                    {"pins", std::move(pins)},
                    {"tacks", std::move(tacks)},
                    {"elastics", std::move(elastics)},
                    {"maps", std::move(maps)},
                    {"interfacing", std::move(interfacing)},
                    {"prints", std::move(prints)},
                    {"motion", motion_json(project.motion)},
                    {"scene", scene_json(project.scene)}};
    return root.dump(2) + "\n";
}

std::optional<Project> from_json(std::string_view text, Message& error) {
    const json root = json::parse(text.begin(), text.end(), nullptr, false);
    if (root.is_discarded()) {
        error = Message{"project.error.not_json", {}};
        return std::nullopt;
    }
    Reader read;
    Project project;
    // A newer file is reported as such before its unknown keys are.
    int version = project_schema;
    if (root.is_object() && root.contains("schema") && root["schema"].is_number_integer()) {
        const json& schema = root["schema"];
        if (schema < 1 || schema > project_schema) {
            error = Message{"project.error.schema", {{"version", schema.dump()}}};
            return std::nullopt;
        }
        version = schema.get<int>();
    }
    // Schema 1 (M1) had no seams, fabrics or assignments, schema 2 (ADR 0003) no pins, tacks,
    // scene or seam welding, schema 3 (ADR 0005) no elastics, schema 4 (ADR 0007) no maps or
    // interfacing, and schema 5 (ADR 0009) no motion: they read as a project with none, and the
    // default scene.
    const std::initializer_list<const char*> v1{"schema", "units", "pieces", "backgrounds"};
    const std::initializer_list<const char*> v2{"schema", "units",   "pieces",     "backgrounds",
                                                "seams",  "fabrics", "assignments"};
    const std::initializer_list<const char*> v3{"schema", "units",   "pieces",      "backgrounds",
                                                "seams",  "fabrics", "assignments", "pins",
                                                "tacks",  "scene"};
    const std::initializer_list<const char*> v4{"schema", "units",   "pieces",      "backgrounds",
                                                "seams",  "fabrics", "assignments", "pins",
                                                "tacks",  "scene",   "elastics"};
    const std::initializer_list<const char*> v5{
        "schema", "units", "pieces", "backgrounds", "seams", "fabrics",     "assignments",
        "pins",   "tacks", "scene",  "elastics",    "maps",  "interfacing", "prints"};
    const std::initializer_list<const char*> v6{
        "schema",   "units",       "pieces",      "backgrounds", "seams",
        "fabrics",  "assignments", "pins",        "tacks",       "scene",
        "elastics", "maps",        "interfacing", "prints",      "motion"};
    const std::array versions{v1, v2, v3, v4, v5, v6};
    read.version = version;
    if (read.keys(root, "project", versions.at(static_cast<std::size_t>(version - 1)))) {
        read.integer(root["schema"], "schema");
        if (read.text(root["units"], "units") != "mm") {
            read.fail("project.error.bad_value", "units");
        }
        read.each(root["pieces"], "pieces", [&](const json& p, const std::string& at) {
            project.pieces.push_back(read.piece(p, at));
        });
        read.each(root["backgrounds"], "backgrounds", [&](const json& b, const std::string& at) {
            project.backgrounds.push_back(read.background(b, at));
        });
        if (version >= 2) {
            read.each(root["seams"], "seams", [&](const json& j, const std::string& at) {
                project.seams.push_back(read.seam(j, at));
            });
            read.each(root["fabrics"], "fabrics", [&](const json& j, const std::string& at) {
                project.fabrics.push_back(read.fabric_entry(j, at));
            });
            project.assignments = read.assignments(root["assignments"], "assignments");
        }
        if (version >= 3) {
            read.each(root["pins"], "pins", [&](const json& j, const std::string& at) {
                project.pins.push_back(read.pin(j, at));
            });
            read.each(root["tacks"], "tacks", [&](const json& j, const std::string& at) {
                project.tacks.push_back(read.tack(j, at));
            });
            project.scene = read.scene(root["scene"], "scene");
        }
        if (version >= 4) {
            read.each(root["elastics"], "elastics", [&](const json& j, const std::string& at) {
                project.elastics.push_back(read.elastic(j, at));
            });
        }
        if (version >= 5) {
            read.each(root["maps"], "maps", [&](const json& j, const std::string& at) {
                project.maps.push_back(read.map(j, at));
            });
            read.each(root["interfacing"], "interfacing",
                      [&](const json& j, const std::string& at) {
                          project.interfacing.push_back(read.interfacing(j, at));
                      });
            read.each(root["prints"], "prints", [&](const json& j, const std::string& at) {
                project.prints.push_back(read.print(j, at));
            });
        }
        if (version >= 6) {
            project.motion = read.motion(root["motion"], "motion");
        }
    }
    if (!read.ok()) {
        error = read.error;
        return std::nullopt;
    }
    if (version < 4 && project.scene.body.source == BodySource::builtin) {
        migrate_body_frame(project);
    }
    if (std::optional<Message> invalid = validate(project)) {
        error = *invalid;
        return std::nullopt;
    }
    return project;
}

} // namespace fuail::pattern
