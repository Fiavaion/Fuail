// Bending stiffness from the outline of a drape (ADR 0013). Drapes are chaotic: a change of 0.1% in
// the stiffness of limp cloth puts its folds elsewhere. So each simulated swatch is led into the
// folds of the photo, let go but for a slight hold, and seen to differ from the photo by an amount
// that changes smoothly with its stiffness. A surface through many such drapes gives the
// stiffness, and how sure it is.
#include "outline.hpp"

#include <fuail/core/fabric_tests.hpp>
#include <fuail/core/mesh.hpp>
#include <fuail/core/swatch.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <memory>
#include <mutex>
#include <numbers>
#include <numeric>
#include <opencv2/core.hpp>
#include <random>
#include <thread>
#include <utility>

namespace fuail::assist {

using pattern::Vec2;

namespace {

constexpr double frame_s = 1.0 / 30.0;

// Bending stiffness by its logarithm, µN·m.
struct Stiffness {
    double warp = 0.0;
    double weft = 0.0;
};

// How a swatch is led into the photo's folds. Several ways are mixed, since each leaves the cloth a
// little differently, and that spread is part of how sure the answer is.
struct Leading {
    double hold = 1.0;    // while led: the share of the cloth's weight for each 10 mm out of place
    double stiffer = 1.0; // the cloth starts this many times stiffer, so that small folds come last
    unsigned seed = 0;    // of the unevenness it starts with
};
constexpr double slight_hold = 0.03; // once let go
constexpr double lead_s = 1.5;

struct Drape {
    Stiffness stiffness;
    double particle_mm = 0.0;
    Outline outline{};
    double misfit_mm = 0.0;
    std::vector<sim::Vec3f> positions;
};

double misfit(const Outline& a, const Outline& b) {
    double sum = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        sum += (a[i] - b[i]) * (a[i] - b[i]);
    }
    return std::sqrt(sum / static_cast<double>(a.size()));
}

double area(const Outline& outline) {
    return 0.5 * degree *
           std::transform_reduce(outline.begin(), outline.end(), outline.begin(), 0.0);
}

// The simulated test. Each drape has a mesh of its own, since where the particles happen to lie
// moves the folds by several millimetres; what they share is the cloth.
class Test {
public:
    Test(const DrapedSwatch& swatch, const fabric::Parameters& cloth, const std::atomic<bool>* stop)
        : swatch_(swatch), cloth_(cloth), stop_(stop) {
        const double ring = std::numbers::pi *
                            (sim::drape_swatch_mm * sim::drape_swatch_mm -
                             swatch.support.diameter_mm * swatch.support.diameter_mm) /
                            4.0;
        weight_n_ = cloth.density_g_m2 * 1e-3 * ring * 1e-6 * fabric::gravity_m_s2;
        step_ = sim::quality_preset(pattern::Quality::normal).step;
        step_.substeps = 1; // only where the cloth comes to rest matters, not how it gets there
        step_.iterations = 10;
        step_.self_collision = false; // so short a drape does not fold onto itself
    }

    [[nodiscard]] double overhang_mm() const {
        return 0.5 * (sim::drape_swatch_mm - swatch_.support.diameter_mm);
    }
    [[nodiscard]] bool stopped() const { return stop_ != nullptr && *stop_; }

    // Lets the swatch fall from flat; with `leading`, into the folds of the photo.
    [[nodiscard]] std::optional<Drape> run(Stiffness stiffness, double particle_mm,
                                           const std::optional<Leading>& leading) const {
        const std::optional<sim::Model> model = build(stiffness, particle_mm);
        if (!model) {
            return std::nullopt;
        }
        const std::unique_ptr<sim::ISolver> solver = sim::make_cpu_solver({.threads = 1});
        solver->build(model->mesh, model->params, model->constraints);
        Drape out{.stiffness = stiffness,
                  .particle_mm = particle_mm,
                  .outline = {},
                  .misfit_mm = 0.0,
                  .positions = model->mesh.positions};
        solver->readPositions(out.positions);
        double longest_s = 6.0;
        if (leading) {
            lead(*model, *solver, *leading, out.positions);
            longest_s = 3.0;
        }
        constexpr int calm = 15;            // frames
        constexpr float rest_speed = 2e-3F; // m/s
        int calm_frames = 0;
        const std::vector<std::uint32_t> edge = edge_of(model->mesh);
        sim::ConstraintSet constraints = model->constraints;
        const auto frames = static_cast<int>(std::ceil(longest_s / frame_s - 1e-6));
        for (int frame = 0; frame < frames && calm_frames < calm && !stopped(); ++frame) {
            if (leading) {
                hold(edge, slight_hold, 1.0, out.positions, constraints);
                solver->updateConstraints(constraints);
            }
            solver->step(static_cast<float>(frame_s), step_);
            solver->readPositions(out.positions);
            calm_frames = solver->stats().max_speed_m_s < rest_speed ? calm_frames + 1 : 0;
        }
        if (stopped()) {
            return std::nullopt;
        }
        out.outline = outline_from(swatch_.eye, model->mesh, out.positions);
        out.misfit_mm = misfit(out.outline, swatch_.outline);
        return out;
    }

    [[nodiscard]] std::optional<sim::Model> build(Stiffness stiffness, double particle_mm) const {
        fabric::Parameters cloth = cloth_;
        cloth.bending_warp_un_m = bounded(stiffness.warp);
        cloth.bending_weft_un_m = bounded(stiffness.weft);
        cloth.bending_bias_un_m.reset();
        const pattern::Project project = sim::drape_project(cloth, swatch_.support.diameter_mm);
        Message error;
        const std::optional<mesh::ProjectMesh> meshed = mesh::mesh_project(
            project, {.particle_distance_mm = particle_mm, .flatness_mm = 0.05}, error);
        return meshed ? sim::build_simulation(project, *meshed, error) : std::nullopt;
    }

private:
    static double bounded(double logarithm) {
        return std::clamp(std::exp(logarithm), fabric::min_bending_un_m, fabric::max_bending_un_m);
    }

    static std::vector<std::uint32_t> edge_of(const sim::SimMesh& mesh) {
        std::vector<std::uint32_t> out;
        for (std::uint32_t v = mesh.piece_vertex_offset[1]; v < mesh.piece_vertex_offset[2]; ++v) {
            const Vec2 q = mesh.pattern_mm[v];
            if (std::hypot(q.x, q.y) > sim::drape_swatch_mm / 2.0 - 0.5) {
                out.push_back(v);
            }
        }
        return out;
    }

    // Draws the edge of the cloth, level, towards where the photo has it in the same direction;
    // `share` of the way there from flat.
    void hold(const std::vector<std::uint32_t>& edge, double strength, double share,
              const std::vector<sim::Vec3f>& positions, sim::ConstraintSet& constraints) const {
        const auto stiffness =
            static_cast<float>(strength * weight_n_ / 0.01 / static_cast<double>(edge.size()));
        constraints.anchors.clear();
        for (const std::uint32_t v : edge) {
            const Place now{positions[v].x * 1e3, positions[v].y * 1e3, positions[v].z * 1e3};
            const Vec2 seen = seen_at(swatch_.eye, now);
            const double out = std::hypot(seen.x, seen.y);
            constexpr double flat = sim::drape_swatch_mm / 2.0;
            const double wanted = flat + share * (at(swatch_.outline, seen) - flat);
            const Place there = place_at(swatch_.eye, (wanted / out) * seen, now[1]);
            constraints.anchors.push_back(
                {v, stiffness, {there[0] * 1e-3, there[1] * 1e-3, there[2] * 1e-3}});
        }
    }

    void lead(const sim::Model& model, sim::ISolver& solver, const Leading& leading,
              std::vector<sim::Vec3f>& positions) const {
        std::mt19937 random(leading.seed);
        constexpr double uneven = 4e-4; // m, from the highest to the lowest
        for (std::uint32_t v = model.mesh.piece_vertex_offset[1];
             v < model.mesh.piece_vertex_offset[2]; ++v) {
            const double u = static_cast<double>(random()) / std::mt19937::max() - 0.5;
            positions[v].y += static_cast<float>(uneven * u);
        }
        solver.writePositions(positions);
        const auto stiffen = [&](double times) {
            std::vector<sim::ElementParamPatch> patches;
            for (std::uint32_t i = 0; i < model.params.hinges.size(); ++i) {
                sim::HingeParams hinge = model.params.hinges[i];
                hinge.stiffness *= static_cast<float>(times);
                patches.emplace_back(sim::HingePatch{i, hinge});
            }
            solver.updateParams(patches);
        };
        const std::vector<std::uint32_t> edge = edge_of(model.mesh);
        sim::ConstraintSet constraints = model.constraints;
        const auto frame = [&](double strength, double share) {
            hold(edge, strength, share, positions, constraints);
            solver.updateConstraints(constraints);
            solver.step(static_cast<float>(frame_s), step_);
            solver.readPositions(positions);
        };
        const int frames = static_cast<int>(lead_s / frame_s);
        // Into the folds, softening the while.
        for (int i = 0; i < frames * 3 / 2 && !stopped(); ++i) {
            const double t = static_cast<double>(i) / frames;
            if (i % 3 == 0) {
                stiffen(std::pow(leading.stiffer, 1.0 - std::min(1.0, t / 1.4)));
            }
            frame(leading.hold, std::min(1.0, t));
        }
        stiffen(1.0);
        // Letting go.
        for (int i = 0; i < frames && !stopped(); ++i) {
            const double t = static_cast<double>(i) / frames;
            frame(leading.hold * std::pow(slight_hold / leading.hold, t), 1.0);
        }
    }

    const DrapedSwatch& swatch_;
    fabric::Parameters cloth_;
    const std::atomic<bool>* stop_;
    double weight_n_ = 0.0;
    sim::StepSettings step_;
};

// --- the surface through the drapes ------------------------------------------------------------

struct Fitted {
    Stiffness value;
    Stiffness spread; // one standard deviation
};

constexpr int surface_terms = 6;

cv::Matx<double, 1, surface_terms> terms(double a, double b) {
    return {1.0, a, b, a * a, a * b, b * b};
}

// Where the photo's outline lies on a quadratic surface through the outlines of the drapes. The
// outlines are taken along the directions in which they vary most, and what the surface leaves
// over in each says how much the photo counts there. `expected` is how far from the middle of the
// drapes' stiffnesses the answer is likely to be.
Fitted fit(const std::vector<Drape>& drapes, const DrapedSwatch& swatch, double expected) {
    const int n = static_cast<int>(drapes.size());
    constexpr int directions = 360;
    std::vector<double> squares;
    squares.reserve(drapes.size());
    for (const Drape& d : drapes) {
        squares.push_back(d.misfit_mm * d.misfit_mm);
    }
    std::vector<double> sorted = squares;
    std::ranges::nth_element(sorted, sorted.begin() + n / 2);
    const double usual = sorted[static_cast<std::size_t>(n / 2)];
    // Drapes in other folds than the photo's say less.
    std::vector<double> weight;
    weight.reserve(squares.size());
    for (const double s : squares) {
        weight.push_back(1.0 / (s + 0.3 * usual + 1e-9));
    }
    const double total = std::accumulate(weight.begin(), weight.end(), 0.0);
    double effective = 0.0;
    Stiffness middle;
    cv::Mat mean = cv::Mat::zeros(1, directions, CV_64F);
    for (int i = 0; i < n; ++i) {
        const auto k = static_cast<std::size_t>(i);
        weight[k] /= total;
        effective += weight[k] * weight[k];
        middle.warp += drapes[k].stiffness.warp / n;
        middle.weft += drapes[k].stiffness.weft / n;
        mean += weight[k] * cv::Mat(1, directions, CV_64F,
                                    const_cast<double*>(drapes[k].outline.data())); // only read
    }
    effective = 1.0 / effective;

    const cv::Mat apart(n, directions, CV_64F);
    for (int i = 0; i < n; ++i) {
        const auto k = static_cast<std::size_t>(i);
        apart.row(i) = std::sqrt(weight[k]) *
                       (cv::Mat(1, directions, CV_64F,
                                const_cast<double*>(drapes[k].outline.data())) - // only read
                        mean);
    }
    const cv::SVD svd(apart);
    const int kept = std::min(16, n / 3);
    const cv::Mat along = svd.vt.rowRange(0, kept).t();
    const cv::Mat photo =
        (cv::Mat(1, directions, CV_64F, const_cast<double*>(swatch.outline.data())) - // only read
         mean) *
        along;

    // The surface, by weighted least squares.
    const cv::Mat f(n, surface_terms, CV_64F);
    const cv::Mat z = apart * along;
    for (int i = 0; i < n; ++i) {
        const auto k = static_cast<std::size_t>(i);
        cv::Mat(std::sqrt(weight[k]) * terms(drapes[k].stiffness.warp - middle.warp,
                                             drapes[k].stiffness.weft - middle.weft))
            .copyTo(f.row(i));
    }
    cv::Mat surface;
    cv::solve(f, z, surface, cv::DECOMP_SVD);
    const cv::Mat left = z - f * surface; // each drape weighed as in the fit
    cv::Mat spread = left.t() * left * (effective / std::max(1.0, effective - surface_terms));
    // The photo's own error: of the traced edge, much the same over ten degrees, and of the scale.
    constexpr double edge_error_mm = 0.3;
    constexpr double alike = 10.0;
    spread += edge_error_mm * edge_error_mm * alike * cv::Mat::eye(kept, kept, CV_64F);
    const cv::Mat scale = (cv::Mat::ones(1, directions, CV_64F) * along) * (swatch.error_mm / 4.0);
    spread += scale.t() * scale;
    cv::Mat inverse;
    cv::invert(spread, inverse, cv::DECOMP_SVD);

    // How likely each stiffness is, over a grid.
    constexpr int cells = 96;
    const double side = 2.5 * expected;
    std::vector<double> unlikely;
    double least = std::numeric_limits<double>::max();
    const auto grid = [&](int i) { return side * (2.0 * i / cells - 1.0); };
    for (int i = 0; i <= cells; ++i) {
        for (int j = 0; j <= cells; ++j) {
            const double a = grid(i);
            const double b = grid(j);
            const cv::Mat d = cv::Mat(terms(a, b)) * surface - photo;
            const cv::Mat cost = d * inverse * d.t();
            unlikely.push_back(0.5 *
                               (cost.at<double>(0, 0) + (a * a + b * b) / (expected * expected)));
            least = std::min(least, unlikely.back());
        }
    }
    double sum = 0.0;
    Stiffness first;
    Stiffness second;
    auto at = unlikely.begin();
    for (int i = 0; i <= cells; ++i) {
        for (int j = 0; j <= cells; ++j) {
            const double p = std::exp(least - *at++);
            sum += p;
            first.warp += p * grid(i);
            first.weft += p * grid(j);
            second.warp += p * grid(i) * grid(i);
            second.weft += p * grid(j) * grid(j);
        }
    }
    first = {first.warp / sum, first.weft / sum};
    return {{middle.warp + first.warp, middle.weft + first.weft},
            {std::sqrt(std::max(0.0, second.warp / sum - first.warp * first.warp)),
             std::sqrt(std::max(0.0, second.weft / sum - first.weft * first.weft))}};
}

// --- the search --------------------------------------------------------------------------------

constexpr int falls = 14;    // from flat, to find the stiffness on the whole
constexpr int wide = 28;     // led, over a wide range
constexpr int nearby = 44;   // led, round where those put the answer
constexpr int close_by = 86; // led, round where these put it

// The i-th of a sequence of points that fills the square from -1 to 1 evenly (Roberts 2018).
Vec2 filling(int i) {
    const auto part = [](double x) { return 2.0 * (x - std::floor(x)) - 1.0; };
    return {part(0.5 + 0.7548776662466927 * (i + 1)), part(0.5 + 0.5698402909980532 * (i + 1))};
}

// The i-th of a sequence that fills 0 to 1 evenly, apart from the one above.
double part_of(int i) {
    const double x = 0.6180339887498949 * (i + 1);
    return x - std::floor(x);
}

class Search {
public:
    Search(const DrapedSwatch& swatch, const fabric::Parameters& cloth, const Progress& progress,
           const std::atomic<bool>* stop, unsigned threads)
        : swatch_(swatch), cloth_(cloth), test_(swatch, cloth, stop), progress_(progress),
          threads_(threads != 0 ? threads : std::max(1U, spare_threads())),
          finest_mm_(std::max(8.0, test_.overhang_mm() / 5.5)) {}

    std::optional<BendingEstimate> run(Message& error) {
        const std::optional<double> whole = on_the_whole(error);
        if (!whole) {
            return std::nullopt;
        }
        // Each round is centred on the answer of the one before, and keeps the drapes near it: the
        // surface is good among its drapes and poor beyond them.
        struct Round {
            int count;
            double both;     // how far the drapes reach, by logarithm: both ways alike
            double between;  // and one way against the other
            double expected; // how far from the middle the answer may be
        };
        constexpr std::array rounds{Round{wide, 0.8, 0.8, 1.0}, Round{nearby, 0.35, 0.5, 0.5},
                                    Round{close_by, 0.35, 0.5, 0.5}};
        Fitted fitted{.value = {*whole, *whole}, .spread = {}};
        std::vector<Drape> drapes;
        for (const Round& round : rounds) {
            constexpr double kept = 0.45;
            std::erase_if(drapes, [&](const Drape& d) {
                return std::abs(d.stiffness.warp - fitted.value.warp) > kept ||
                       std::abs(d.stiffness.weft - fitted.value.weft) > kept;
            });
            std::vector<Drape> more = led(fitted.value, round.count, round.both, round.between);
            if (test_.stopped() || std::ssize(more) < round.count) {
                return failed(error);
            }
            std::ranges::move(more, std::back_inserter(drapes));
            fitted = fit(drapes, swatch_, round.expected);
        }
        spread_ = fitted.spread;
        return result(fitted.value, drapes, error);
    }

private:
    // From the finest to a quarter coarser.
    [[nodiscard]] double particle_mm(int i) const { return finest_mm_ * (1.0 + 0.25 * part_of(i)); }

    static unsigned spare_threads() {
        const unsigned all = std::thread::hardware_concurrency();
        return all > 4 ? all - 2 : all; // the window stays responsive
    }

    std::nullopt_t failed(Message& error) const {
        error = {test_.stopped() ? "assist.error.stopped" : "assist.error.failed", {}};
        return std::nullopt;
    }

    // Runs drapes side by side; what comes back does not depend on how many threads there are.
    std::vector<Drape> side_by_side(int count,
                                    const std::function<std::optional<Drape>(int)>& drape) {
        std::vector<std::optional<Drape>> found(static_cast<std::size_t>(count));
        std::atomic<int> next{0};
        const auto work = [&] {
            for (int i = next++; i < count && !test_.stopped(); i = next++) {
                found[static_cast<std::size_t>(i)] = drape(i);
                const std::lock_guard lock(mutex_);
                ++done_;
                if (progress_) {
                    progress_(static_cast<double>(done_) / (falls + wide + nearby + close_by));
                }
            }
        };
        {
            std::vector<std::jthread> threads;
            threads.reserve(threads_);
            for (unsigned i = 0; i < threads_; ++i) {
                threads.emplace_back(work);
            }
        }
        std::vector<Drape> out;
        for (std::optional<Drape>& d : found) {
            if (d) {
                out.push_back(std::move(*d));
            }
        }
        return out;
    }

    // The stiffness, the same both ways, whose shadow is as large as the photo's.
    std::optional<double> on_the_whole(Message& error) {
        // Bending lengths, as shares of the cloth that hangs over.
        constexpr double limpest = 0.12;
        constexpr double stiffest = 1.1;
        const double weight = cloth_.density_g_m2 * 1e-3 * fabric::gravity_m_s2; // N/m²
        const auto share = [](int i) {
            return std::log(limpest) + std::log(stiffest / limpest) * i / (falls - 1);
        };
        const auto stiffness = [&](double log_share) {
            const double length = std::exp(log_share) * test_.overhang_mm() * 1e-3; // m
            return std::log(weight * length * length * length * 1e6);
        };
        const std::vector<Drape> drapes = side_by_side(falls, [&](int i) {
            const double k = stiffness(share(i));
            return test_.run({k, k}, 13.0, std::nullopt);
        });
        if (drapes.size() < falls) {
            return failed(error);
        }
        // A smooth curve through the shadows' areas.
        constexpr int powers = 4;
        cv::Mat f(falls, powers, CV_64F);
        cv::Mat areas(falls, 1, CV_64F);
        for (int i = 0; i < falls; ++i) {
            for (int p = 0; p < powers; ++p) {
                f.at<double>(i, p) = std::pow(share(i), p);
            }
            areas.at<double>(i, 0) = area(drapes[static_cast<std::size_t>(i)].outline);
        }
        cv::Mat curve;
        cv::solve(f, areas, curve, cv::DECOMP_SVD);
        const double wanted = area(swatch_.outline);
        constexpr int steps = 400;
        double nearest = std::numeric_limits<double>::max();
        double best = 0.0;
        for (int i = 0; i <= steps; ++i) {
            const double x = share(0) + (share(falls - 1) - share(0)) * i / steps;
            double there = 0.0;
            for (int p = 0; p < powers; ++p) {
                there += curve.at<double>(p, 0) * std::pow(x, p);
            }
            if (std::abs(there - wanted) < nearest) {
                nearest = std::abs(there - wanted);
                best = x;
            }
        }
        // So limp that it hangs straight down, or so stiff that it hardly bends: the outline says
        // little (PRD R10).
        constexpr double too_limp = 0.25;
        constexpr double too_stiff = 1.0;
        if (std::exp(best) < too_limp) {
            error = limp();
            return std::nullopt;
        }
        if (std::exp(best) > too_stiff) {
            error = {"assist.retake.stiff", {}};
            return std::nullopt;
        }
        return stiffness(best);
    }

    [[nodiscard]] Message limp() const {
        return swatch_.support.diameter_mm < wide_support_mm - 5.0
                   ? Message{"assist.retake.limp",
                             {{"diameter", std::to_string(std::lround(wide_support_mm))}}}
                   : Message{"assist.retake.too_limp", {}};
    }

    // `led_` numbers the drapes of all rounds, so that no two are of the same cloth and mesh.
    std::vector<Drape> led(Stiffness centre, int count, double both, double between) {
        const int first = std::exchange(led_, led_ + count);
        return side_by_side(count, [&, centre, both, between, first](int k) {
            const int i = first + k;
            const Vec2 p = filling(i);
            const Stiffness stiffness{centre.warp + both * p.x + 0.5 * between * p.y,
                                      centre.weft + both * p.x - 0.5 * between * p.y};
            constexpr std::array holds{1.5, 3.0};
            constexpr std::array stiffer{4.0, 8.0, 20.0};
            constexpr unsigned seeds = 7;
            const auto way = static_cast<std::size_t>(i);
            return test_.run(stiffness, particle_mm(i),
                             Leading{.hold = holds[way % holds.size()],
                                     .stiffer = stiffer[way % stiffer.size()],
                                     .seed = 1 + static_cast<unsigned>(i) % seeds});
        });
    }

    std::optional<BendingEstimate> result(Stiffness value, std::vector<Drape>& drapes,
                                          Message& error) {
        Drape& best = *std::ranges::min_element(drapes, {}, &Drape::misfit_mm);
        // The surface is no better than this, however well the drapes agree.
        constexpr double least_spread = 0.09;
        constexpr double ninety_five = 1.96;
        const auto band = [&](double logarithm, double spread) {
            const double reach = ninety_five * std::hypot(spread, least_spread);
            return Band{std::exp(logarithm), std::exp(logarithm - reach),
                        std::exp(logarithm + reach)};
        };
        // So coarse a mesh bends this much too easily along the warp, against meshes of 6 and 7 mm.
        constexpr double warp_bias = 0.05;
        BendingEstimate out;
        out.warp = band(value.warp - warp_bias, spread_.warp);
        out.weft = band(value.weft, spread_.weft);
        out.misfit_mm = best.misfit_mm;
        constexpr double most_misfit_mm = 4.5;
        constexpr double most_spread = 0.3; // a third more or less
        if (out.misfit_mm > most_misfit_mm || std::max(spread_.warp, spread_.weft) > most_spread) {
            error = {"assist.retake.no_match", {}};
            return std::nullopt;
        }
        const std::optional<sim::Model> model = test_.build(best.stiffness, best.particle_mm);
        if (!model) {
            return failed(error);
        }
        out.outline = best.outline;
        out.positions = std::move(best.positions);
        out.triangles = model->mesh.triangles;
        return out;
    }

    const DrapedSwatch& swatch_;
    const fabric::Parameters& cloth_;
    Test test_;
    const Progress& progress_;
    unsigned threads_;
    double finest_mm_; // particle distance: a few particles across the cloth that hangs over
    Stiffness spread_;
    std::mutex mutex_; // guards done_ and the calls of progress_
    int done_ = 0;
    int led_ = 0; // drapes led so far
};

} // namespace

std::optional<BendingEstimate> estimate_bending(const DrapedSwatch& swatch,
                                                const fabric::Parameters& cloth, Message& error,
                                                const Progress& progress,
                                                const std::atomic<bool>* stop, unsigned threads) {
    error = {};
    fabric::Fabric checked;
    checked.name = "Swatch";
    checked.parameters = cloth;
    if (const std::optional<Message> problem = fabric::validate(checked, "fabric", "fabric")) {
        error = *problem;
        return std::nullopt;
    }
    try {
        return Search(swatch, cloth, progress, stop, threads).run(error);
    } catch (const cv::Exception&) {
        error = {"assist.error.failed", {}};
        return std::nullopt;
    }
}

} // namespace fuail::assist
