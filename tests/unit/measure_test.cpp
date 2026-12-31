// Body measurements, tapes, the measurement fit and arrangement points of the built-in body
// (FR-AVA-02, FR-AVA-03, FR-AVA-04, FR-AVA-06; milestone M3 criteria C1 to C4 and C6).
#include <fuail/core/body_file.hpp>
#include <fuail/core/measure.hpp>
#include <fuail/core/pattern.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <optional>
#include <ostream> // doctest only forward-declares it; printing std::string needs the definition.
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace fuail::avatar;
using fuail::pattern::arrangement_names;
using fuail::pattern::measurement_names;

namespace {

const BodyModel& model() {
    static const BodyModel loaded = [] {
        std::string error;
        std::optional<BodyModel> body = BodyModel::builtin(error);
        REQUIRE_MESSAGE(body.has_value(), error);
        return std::move(*body);
    }();
    return loaded;
}

std::vector<float> values_with(std::initializer_list<std::pair<const char*, float>> changes) {
    std::vector<float> values = model().default_values();
    for (const auto& [parameter, value] : changes) {
        const std::optional<std::size_t> index = model().find_parameter(parameter);
        REQUIRE_MESSAGE(index.has_value(), parameter);
        values[*index] = value;
    }
    return values;
}

Shape shape_of(std::span<const float> values) {
    std::optional<Shape> shape = model().shape(values);
    REQUIRE(shape.has_value());
    return std::move(*shape);
}

std::map<std::string, double> measurements_of(const Shape& shape) {
    const std::optional<std::vector<Measurement>> measured = measure(model(), shape);
    REQUIRE(measured.has_value());
    std::map<std::string, double> out;
    for (const Measurement& m : *measured) {
        out[std::string(m.name)] = m.value_mm;
    }
    return out;
}

double distance(Vec3 a, Vec3 b) {
    const double dx = a.x - b.x;
    const double dy = a.y - b.y;
    const double dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

float dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// Distance from p to the triangle abc (closest point by Voronoi regions, as in Ericson,
// Real-Time Collision Detection, 5.1.5).
double point_triangle(Vec3 p, Vec3 a, Vec3 b, Vec3 c) {
    const auto sub = [](Vec3 u, Vec3 v) { return Vec3{u.x - v.x, u.y - v.y, u.z - v.z}; };
    const Vec3 ab = sub(b, a);
    const Vec3 ac = sub(c, a);
    const auto at = [&](double v, double w) {
        const Vec3 q{static_cast<float>(a.x + v * ab.x + w * ac.x),
                     static_cast<float>(a.y + v * ab.y + w * ac.y),
                     static_cast<float>(a.z + v * ab.z + w * ac.z)};
        return distance(p, q);
    };
    const double d1 = dot(ab, sub(p, a));
    const double d2 = dot(ac, sub(p, a));
    if (d1 <= 0 && d2 <= 0) {
        return at(0, 0);
    }
    const double d3 = dot(ab, sub(p, b));
    const double d4 = dot(ac, sub(p, b));
    if (d3 >= 0 && d4 <= d3) {
        return at(1, 0);
    }
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) {
        return at(d1 / (d1 - d3), 0);
    }
    const double d5 = dot(ab, sub(p, c));
    const double d6 = dot(ac, sub(p, c));
    if (d6 >= 0 && d5 <= d6) {
        return at(0, 1);
    }
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) {
        return at(0, d2 / (d2 - d6));
    }
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) {
        const double w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return at(1 - w, w);
    }
    const double scale = 1.0 / (va + vb + vc);
    return at(vb * scale, vc * scale);
}

// Distance from p to the body's surface, metres.
double surface_distance(std::span<const Vec3> vertices, Vec3 p) {
    double best = std::numeric_limits<double>::infinity();
    for (const auto& t : model().triangles()) {
        best = std::min(best, point_triangle(p, vertices[t[0]], vertices[t[1]], vertices[t[2]]));
    }
    return best;
}

Vec3 surface_point(const ArrangementFrame& f) {
    return {f.origin.x - f.clearance * f.z.x, f.origin.y - f.clearance * f.z.y,
            f.origin.z - f.clearance * f.z.z};
}

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

// Ten random bodies of the model: macros anywhere in range, measurement modifiers within half
// their range. mt19937 is the same on every platform, and the mapping to [0, 1) is written out,
// so the bodies are too.
std::vector<std::vector<float>> random_bodies() {
    std::mt19937 random(20261210U);
    const auto uniform = [&random] {
        return static_cast<float>(random() >> 8U) / static_cast<float>(1U << 24U);
    };
    std::vector<std::vector<float>> out;
    for (int i = 0; i < 10; ++i) {
        std::vector<float> values = model().default_values();
        for (std::size_t p = 0; p < values.size(); ++p) {
            const float u = uniform();
            values[p] = model().parameters()[p].anchors.front() == 0.0F ? u : u - 0.5F;
        }
        out.push_back(std::move(values));
    }
    return out;
}

// Ten sizes from small to large, women's then men's, as a size chart in mixed units as one might
// type it from a pattern company's table. `Neck` is the collar size.
constexpr std::string_view size_chart_csv =
    "Size,Height (cm),Bust (cm),Underbust (cm),Waist (cm),High hip (cm),Hip (cm),"
    "Shoulder width (mm),Neck (in),Bicep (cm),Wrist (cm),Arm length (cm),"
    "Back waist length (cm),Inseam (in),Thigh (cm),Calf (cm)\n"
    "Women 6,158,80,69,62,76,86,370,12.75,24,14.5,56,39,29,49,32\n"
    "Women 10,163,86,74,68,82,92,380,13.25,26,15,57,40,30,53,33.5\n"
    "Women 14,166,96,82,78,92,102,390,13.75,29,15.5,58,40.5,30.5,58,35\n"
    "Women 18,168,106,92,89,103,112,400,14.5,32,16,58.5,41,30.5,63,37\n"
    "Women 22,170,118,103,102,116,124,410,15,36,17,59,41.5,31,68,39\n"
    "Men S,172,90,84,76,84,92,420,14.5,28,16.5,60,43,31,52,35\n"
    "Men M,177,98,92,84,91,98,440,15.25,30,17,62,44,32,55,36.5\n"
    "Men L,181,106,100,94,100,104,455,16,32,17.5,63,45,32.5,58,38\n"
    "Men XL,184,116,110,104,109,110,470,16.75,34.5,18,64,46,33,61,39.5\n"
    "Men XXL,186,126,120,116,119,117,485,17.5,37,18.5,64.5,46.5,33,64,41\n";

const char* const torso_points[] = {"front_bodice", "back_bodice", "side_l",    "side_r",
                                    "collar",       "waist_front", "waist_back"};

} // namespace

TEST_CASE("FR-AVA-02, C2: the default body's measurements are reported in millimetres") {
    const std::map<std::string, double> m = measurements_of(shape_of(model().default_values()));
    REQUIRE(m.size() == measurement_names.size());
    for (const auto& [name, value] : m) {
        MESSAGE(name << " " << value << " mm");
    }
    // An adult of average build (MakeHuman's default, between female and male), in mm.
    CHECK(m.at("height") == doctest::Approx(1837.9).epsilon(0.01));
    CHECK(m.at("height") > m.at("inseam"));
    CHECK(m.at("inseam") > 700.0);
    CHECK(m.at("hip") > m.at("waist"));
    CHECK(m.at("bust") > m.at("underbust"));
    CHECK(m.at("underbust") > m.at("waist"));
    CHECK(m.at("neck") > m.at("wrist"));
    CHECK(m.at("thigh") > m.at("calf"));
    CHECK(m.at("calf") > m.at("bicep"));
    for (const auto& [name, value] : m) {
        CHECK_MESSAGE(value > 100.0, name);
        CHECK_MESSAGE(value < 2000.0, name);
    }
}

TEST_CASE("FR-AVA-01, C2: the reported height rises monotonically with the height control") {
    double previous = 0.0;
    for (int step = 0; step <= 10; ++step) {
        const float value = static_cast<float>(step) / 10.0F;
        const double height =
            measurements_of(shape_of(values_with({{"height", value}}))).at("height");
        INFO("height " << value << " -> " << height << " mm");
        CHECK(height > previous + 10.0);
        previous = height;
    }
}

TEST_CASE("FR-AVA-02: each measurement follows its own modifier") {
    const std::pair<const char*, const char*> pairs[] = {
        {"bust", "measure-bust-circ"},
        {"underbust", "measure-underbust-circ"},
        {"waist", "measure-waist-circ"},
        {"hip", "measure-hips-circ"},
        {"neck", "measure-neck-circ"},
        {"bicep", "measure-upperarm-circ"},
        {"wrist", "measure-wrist-circ"},
        {"thigh", "measure-thigh-circ"},
        {"calf", "measure-calf-circ"},
        {"shoulder_width", "measure-shoulder-dist"},
        {"back_waist_length", "measure-napetowaist-dist"},
        {"arm_length", "measure-upperarm-length"},
        {"inseam", "measure-upperleg-height"}};
    for (const auto& [measurement, modifier] : pairs) {
        const double low =
            measurements_of(shape_of(values_with({{modifier, -1.0F}}))).at(measurement);
        const double high =
            measurements_of(shape_of(values_with({{modifier, 1.0F}}))).at(measurement);
        INFO(measurement << " " << low << " to " << high << " mm");
        CHECK(high > low + 5.0);
    }
}

TEST_CASE("FR-AVA-03, C3: every measurement has a tape on or round the body of its length") {
    const Shape shape = shape_of(values_with({{"gender", 0.0F}, {"weight", 0.7F}}));
    const std::optional<std::vector<Measurement>> measured = measure(model(), shape);
    REQUIRE(measured.has_value());
    REQUIRE(measured->size() == measurement_names.size());
    double worst = 0.0;
    for (std::size_t i = 0; i < measured->size(); ++i) {
        const Measurement& m = (*measured)[i];
        INFO(m.name);
        CHECK(m.name == measurement_names[i]);
        const Tape& tape = m.tape;
        REQUIRE(tape.points.size() >= 2);
        // The length of the polyline as drawn, from its float points.
        double length = 0.0;
        for (std::size_t p = 0; p + 1 < tape.points.size(); ++p) {
            length += distance(tape.points[p], tape.points[p + 1]);
        }
        if (tape.closed) {
            length += distance(tape.points.back(), tape.points.front());
        }
        worst = std::max(worst, std::abs(length * 1000.0 - m.value_mm));
        CHECK(std::abs(length * 1000.0 - m.value_mm) < 0.5);
        CHECK(tape.length_mm == m.value_mm);
        // Girths are closed and lie on the surface; lengths run between body points, and the
        // height and the inside leg drop to the floor.
        CHECK(tape.closed == (measurement_tolerance_mm(m.name) == 10.0));
        for (std::size_t p = 0; p < tape.points.size(); ++p) {
            const Vec3 q = tape.points[p];
            if ((m.name == "height" && p == 0) || (m.name == "inseam" && p == 1)) {
                CHECK(q.y == 0.0F);
            } else {
                CHECK(surface_distance(shape.vertices, q) < 0.0005);
            }
        }
    }
    MESSAGE("worst tape length against its measurement: " << worst << " mm");
}

TEST_CASE("FR-AVA-03, C3: a custom tape reports the straight and the over-the-surface length") {
    const Shape shape = shape_of(model().default_values());
    const auto point = [&shape](const char* name) {
        return shape.vertices[*model().find_landmark(name)];
    };

    // Down the centre back it is the back waist length.
    const std::optional<CustomTape> back =
        custom_tape(model(), shape, point("nape"), point("waist_back"));
    REQUIRE(back.has_value());
    CHECK(back->straight.points.size() == 2);
    CHECK(back->straight.length_mm ==
          doctest::Approx(distance(point("nape"), point("waist_back")) * 1000.0));
    CHECK(back->surface.length_mm ==
          doctest::Approx(measurements_of(shape).at("back_waist_length")).epsilon(0.01));
    CHECK(back->surface.length_mm >= back->straight.length_mm);

    // Over the shoulder from the side neck point to the elbow: longer than straight, and every
    // point of it on the surface.
    const std::optional<CustomTape> over =
        custom_tape(model(), shape, point("neck_side_l"), point("elbow_l"));
    REQUIRE(over.has_value());
    CHECK(over->surface.length_mm > over->straight.length_mm + 5.0);
    CHECK(over->surface.length_mm < over->straight.length_mm * 1.5);
    CHECK(distance(over->surface.points.front(), point("neck_side_l")) == 0.0);
    CHECK(distance(over->surface.points.back(), point("elbow_l")) == 0.0);
    for (const Vec3& q : over->surface.points) {
        CHECK(surface_distance(shape.vertices, q) < 0.0005);
    }
    MESSAGE("side neck point to elbow: straight "
            << over->straight.length_mm << " mm, over the surface " << over->surface.length_mm
            << " mm");

    // The same point twice is not a tape.
    CHECK_FALSE(custom_tape(model(), shape, point("nape"), point("nape")).has_value());
}

TEST_CASE("FR-AVA-02, C1: ten random bodies of the model are fitted within tolerance") {
    double worst_length = 0.0;
    double worst_girth = 0.0;
    double slowest = 0.0;
    for (const std::vector<float>& values : random_bodies()) {
        const std::map<std::string, double> targets = measurements_of(shape_of(values));
        const auto start = std::chrono::steady_clock::now();
        const std::optional<FitResult> result = fit(model(), targets);
        slowest = std::max(slowest, seconds_since(start));
        REQUIRE(result.has_value());
        CHECK(result->unmet.empty());
        REQUIRE(result->measurements.size() == measurement_names.size());
        for (const FitMeasurement& m : result->measurements) {
            INFO(m.name << " target " << m.target_mm << " achieved " << m.achieved_mm);
            CHECK(m.met);
            double& worst = m.tolerance_mm == 5.0 ? worst_length : worst_girth;
            worst = std::max(worst, std::abs(m.achieved_mm - m.target_mm));
        }
    }
    MESSAGE("random bodies: worst length error " << worst_length << " mm, worst girth error "
                                                 << worst_girth << " mm, slowest fit " << slowest
                                                 << " s");
    CHECK(worst_length <= 5.0);
    CHECK(worst_girth <= 10.0);
    // C1's timing is read from this line on an idle development laptop; under load (parallel
    // builds) a wall-clock check here fails for no fault of the fit, so it only warns.
    WARN(slowest < 2.0);
}

TEST_CASE("FR-AVA-02, FR-AVA-04, C1, C4: each size-chart row is fitted, or the fit lists exactly "
          "what it could not meet") {
    const fuail::pattern::SizeChart chart = fuail::pattern::read_size_chart(size_chart_csv);
    REQUIRE(chart.problems.empty());
    REQUIRE(chart.rows.size() == 10);
    CHECK(chart.rows[0].measurements.at("neck") == doctest::Approx(323.85));   // 12.75 in
    CHECK(chart.rows[0].measurements.at("height") == doctest::Approx(1580.0)); // 158 cm
    CHECK(chart.rows[0].measurements.at("shoulder_width") == 370.0);           // mm
    double slowest = 0.0;
    std::size_t unmet = 0;
    for (const fuail::pattern::SizeChartRow& row : chart.rows) {
        REQUIRE(row.measurements.size() == measurement_names.size());
        const auto start = std::chrono::steady_clock::now();
        const std::optional<FitResult> result = fit(model(), row.measurements);
        slowest = std::max(slowest, seconds_since(start));
        REQUIRE(result.has_value());
        // The unmet list names exactly the measurements outside their tolerance, in order.
        std::vector<std::string> expected;
        std::string report;
        for (const FitMeasurement& m : result->measurements) {
            CHECK(m.met == (std::abs(m.achieved_mm - m.target_mm) <= m.tolerance_mm));
            if (!m.met) {
                expected.push_back("body.fit.unmet." + m.name);
                report += " " + m.name + " " + std::to_string(m.target_mm) + " -> " +
                          std::to_string(m.achieved_mm);
            }
        }
        std::vector<std::string> listed;
        for (const fuail::Message& message : result->unmet) {
            listed.push_back(message.key);
            REQUIRE(message.args.size() == 2);
            CHECK(message.args[0].first == "target");
            CHECK(message.args[1].first == "achieved");
        }
        CHECK(listed == expected);
        unmet += expected.size();
        MESSAGE(row.name << ": " << expected.size() << " unmet" << report);
    }
    MESSAGE("size chart: " << unmet << " of " << 10 * measurement_names.size()
                           << " measurements unmet; slowest fit " << slowest << " s");
    // C1's timing is read from this line on an idle development laptop; under load (parallel
    // builds) a wall-clock check here fails for no fault of the fit, so it only warns.
    WARN(slowest < 2.0);
}

TEST_CASE("FR-AVA-02: a fit is deterministic, keeps fixed parameters and stays in range") {
    const std::map<std::string, double> targets{
        {"height", 1650.0}, {"waist", 700.0}, {"hip", 980.0}};
    const std::optional<FitResult> first = fit(model(), targets, {{"gender", 0.0}, {"age", 2.0}});
    const std::optional<FitResult> second = fit(model(), targets, {{"gender", 0.0}, {"age", 2.0}});
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());
    CHECK(first->values == second->values);
    CHECK(first->values[*model().find_parameter("gender")] == 0.0F);
    CHECK(first->values[*model().find_parameter("age")] == 1.0F); // clamped
    for (std::size_t p = 0; p < first->values.size(); ++p) {
        const Parameter& parameter = model().parameters()[p];
        CHECK(first->values[p] >= parameter.anchors.front());
        CHECK(first->values[p] <= parameter.anchors.back());
        // Kept to 1e-4.
        CHECK(std::abs(first->values[p] * 1e4 - std::round(first->values[p] * 1e4)) < 1e-2);
    }
    REQUIRE(first->measurements.size() == 3);
    CHECK(first->measurements[0].name == "height"); // in measurement_names order
    CHECK(first->unmet.empty());

    // Unreachable targets are listed, not refused.
    const std::optional<FitResult> giant = fit(model(), {{"height", 2900.0}});
    REQUIRE(giant.has_value());
    REQUIRE(giant->unmet.size() == 1);
    CHECK(giant->unmet[0].key == "body.fit.unmet.height");
    CHECK(giant->unmet[0].args[0] == std::pair<std::string, std::string>{"target", "2900.0"});

    // Unknown names are refused.
    CHECK_FALSE(fit(model(), {{"chest", 900.0}}).has_value());
    CHECK_FALSE(fit(model(), {{"waist", 700.0}}, {{"shoe_size", 1.0}}).has_value());

    // The project-facing form: every parameter by name.
    const std::optional<fuail::pattern::BodyFit> body = fuail::pattern::fit_builtin_body(targets);
    REQUIRE(body.has_value());
    CHECK(body->parameters.size() == model().parameters().size());
    CHECK(body->unmet.empty());
}

TEST_CASE("FR-AVA-06, C6: arrangement points lie on the body and follow its shape") {
    const std::vector<std::vector<float>> sizes{
        values_with({{"height", 0.0F}, {"weight", 0.2F}, {"gender", 0.0F}}),
        values_with({{"gender", 0.0F}}),
        model().default_values(),
        values_with({{"gender", 1.0F}, {"muscle", 0.8F}}),
        values_with({{"height", 1.0F}, {"weight", 1.0F}, {"gender", 1.0F}}),
    };
    std::vector<std::map<std::string, ArrangementFrame>> frames;
    for (const std::vector<float>& values : sizes) {
        const Shape shape = shape_of(values);
        std::map<std::string, ArrangementFrame>& here = frames.emplace_back();
        for (const std::string_view name : arrangement_names) {
            INFO(name);
            const std::optional<ArrangementFrame> f = arrangement_frame(model(), shape, name);
            REQUIRE(f.has_value());
            // An orthonormal, right-handed frame with y up.
            CHECK(std::abs(dot(f->x, f->x) - 1.0F) < 1e-4F);
            CHECK(std::abs(dot(f->y, f->y) - 1.0F) < 1e-4F);
            CHECK(std::abs(dot(f->z, f->z) - 1.0F) < 1e-4F);
            CHECK(std::abs(dot(f->x, f->y)) < 1e-4F);
            CHECK(std::abs(dot(f->y, f->z)) < 1e-4F);
            const Vec3 x_cross_y{f->x.y * f->y.z - f->x.z * f->y.y,
                                 f->x.z * f->y.x - f->x.x * f->y.z,
                                 f->x.x * f->y.y - f->x.y * f->y.x};
            CHECK(dot(x_cross_y, f->z) > 0.999F);
            CHECK(f->y.y > 0.3F);
            // The origin less the clearance is a surface point; the origin stands clear, by the
            // base clearance plus whatever juts out further over a torso point's span (the bust,
            // the shoulder blades, the buttocks below the back waist).
            CHECK(f->clearance >= 0.015F);
            CHECK(f->clearance < 0.15F);
            CHECK(f->wrap_radius > 0.03F);
            // The bodice points stand at the middle of their span, not on their section.
            if (!name.ends_with("_bodice")) {
                CHECK(surface_distance(shape.vertices, surface_point(*f)) < 0.002);
            }
            CHECK(surface_distance(shape.vertices, f->origin) > 0.01);
            here.emplace(std::string(name), *f);
        }
        // A front and a back lie on one circle round the torso, level with each other.
        const ArrangementFrame& front = here.at("front_bodice");
        const ArrangementFrame& back = here.at("back_bodice");
        CHECK(std::abs(front.wrap_radius - back.wrap_radius) < 1e-5F);
        CHECK(std::abs(front.origin.y - back.origin.y) < 1e-5F);
        CHECK(std::abs(front.origin.z - back.origin.z - 2.0F * front.wrap_radius) < 1e-4F);
        // Left and right are mirror images.
        for (const char* side : {"side", "upper_arm", "forearm", "thigh"}) {
            const ArrangementFrame& l = here.at(std::string(side) + "_l");
            const ArrangementFrame& r = here.at(std::string(side) + "_r");
            CHECK(std::abs(l.origin.x + r.origin.x) < 1e-3F);
            CHECK(std::abs(l.origin.y - r.origin.y) < 1e-3F);
        }
    }
    // Every point moves with the body: from the short slight body to the tall heavy one, each
    // origin moves by more than 20 mm, and each torso point rises.
    for (const std::string_view name : arrangement_names) {
        const ArrangementFrame& small = frames.front().at(std::string(name));
        const ArrangementFrame& large = frames.back().at(std::string(name));
        CHECK_MESSAGE(distance(small.origin, large.origin) > 0.02, name);
    }
    for (const char* name : torso_points) {
        CHECK_MESSAGE(frames.back().at(name).origin.y > frames.front().at(name).origin.y + 0.1F,
                      name);
    }
    // A larger waist moves the waist points' surface points out (the back origin stays clear of
    // the buttocks below, which the waist hardly changes).
    const Shape narrow = shape_of(values_with({{"measure-waist-circ", -1.0F}}));
    const Shape wide = shape_of(values_with({{"measure-waist-circ", 1.0F}}));
    CHECK(surface_point(*arrangement_frame(model(), wide, "waist_front")).z >
          surface_point(*arrangement_frame(model(), narrow, "waist_front")).z + 0.005F);
    CHECK(surface_point(*arrangement_frame(model(), wide, "waist_back")).z <
          surface_point(*arrangement_frame(model(), narrow, "waist_back")).z - 0.005F);
    CHECK_FALSE(arrangement_frame(model(), narrow, "shoulder").has_value());
}

TEST_CASE("FR-AVA-05, FR-AVA-06: arrangement points follow the pose") {
    const Shape shape = shape_of(model().default_values());
    const std::vector<Mat3> t_pose = *model().pose_rotations("t");
    const Posed posed = *model().pose(shape, t_pose);
    for (const std::string_view name : arrangement_names) {
        INFO(name);
        const std::optional<ArrangementFrame> f = arrangement_frame(model(), shape, name, t_pose);
        REQUIRE(f.has_value());
        if (name.ends_with("_bodice")) { // off the surface; the torso hardly moves
            const ArrangementFrame at_rest = *arrangement_frame(model(), shape, name);
            CHECK(distance(f->origin, at_rest.origin) < 0.02);
        } else {
            CHECK(surface_distance(posed.vertices, surface_point(*f)) < 0.005);
        }
    }
    // In the T pose the upper arms are level, so their frames' y runs along the arm, inwards.
    const ArrangementFrame arm = *arrangement_frame(model(), shape, "upper_arm_l", t_pose);
    CHECK(std::abs(arm.y.y) < 0.2F);
    CHECK(arm.y.x < -0.9F);
    // No rotations is the rest pose, the same as identities.
    const std::vector<Mat3> identities(model().joints().size());
    const ArrangementFrame rest = *arrangement_frame(model(), shape, "forearm_l");
    const ArrangementFrame same = *arrangement_frame(model(), shape, "forearm_l", identities);
    CHECK(distance(rest.origin, same.origin) < 1e-5);
    CHECK_FALSE(
        arrangement_frame(model(), shape, "forearm_l", std::span(identities).first(3)).has_value());
}
