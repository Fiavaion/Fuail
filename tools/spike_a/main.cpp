// Spike A driver. Commands:
//   cantilever [--solver cpu|cpu64|gpu] [--cell m] [--substeps S] [--iterations N] [--init mode]
//              [--rho r] [--jacobi yes --gamma g] [--patch P] [--max-time s] [--offset m]
//   sweep      [--solver cpu|gpu] [--cell m] [--init mode] [--rhos r1,r2] [--gammas g1,g2]
//              [--patches P1,P2] [--iteration-list 5,10,20]   cantilever over S x N
//   static     [--cell m]   cantilever equilibrium by L-BFGS in double precision
//   drape      [--solver cpu|gpu] [--n verts-per-side] [--substeps S] [--iterations N] [--frames F]
//   bench      [--method vbd|xpbd] [--substeps S] [--iterations N] [--sizes 100,173,316]
//              [--warmup 30] [--timed 60]   GPU ms per frame
//   parity     [--n verts-per-side] [--frames F]   CPU vs GPU
// Exit 77 when a GPU command finds no adapter (CTest skip).
#include "scenes.hpp"
#include "vbd_cpu.hpp"
#include "vbd_gpu.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

using spike::CpuVbd;
using spike::GpuVbd;
using spike::Scene;
using spike::State;
using spike::StepSettings;

constexpr int skip_exit_code = 77;
float g_stretch_scale = 1.0F; // --stretch-scale k: membrane stiffness multiplier (cantilever)
bool g_trace = false; // --trace yes: energy and shape every 15 frames (cantilever)

struct Args {
    std::string command;
    std::map<std::string, std::string> options;

    [[nodiscard]] std::string get(const std::string& key, const std::string& fallback) const {
        const auto found = options.find(key);
        return found == options.end() ? fallback : found->second;
    }
    [[nodiscard]] double number(const std::string& key, double fallback) const {
        const auto found = options.find(key);
        return found == options.end() ? fallback : std::stod(found->second);
    }
};

StepSettings settings_from(const Args& args) {
    StepSettings s;
    s.substeps = static_cast<int>(args.number("substeps", 5));
    s.iterations = static_cast<int>(args.number("iterations", 10));
    const std::string init = args.get("init", "adaptive");
    s.init = init == "inertia"    ? spike::Init::inertia
             : init == "previous" ? spike::Init::previous
                                  : spike::Init::adaptive;
    s.line_search = args.get("line-search", "no") == "yes";
    s.chebyshev_rho = static_cast<float>(args.number("rho", 0));
    s.jacobi = args.get("jacobi", "no") == "yes";
    s.gamma = static_cast<float>(args.number("gamma", 1));
    s.patch = static_cast<int>(args.number("patch", 0));
    return s;
}

// Runs either solver behind one interface for the scene commands.
class Runner {
public:
    // solver: cpu | gpu; method: vbd | xpbd.
    Runner(const Scene& scene, const std::string& solver, const std::string& method,
           fuail::render::Gpu* gpu) {
        if (method == "xpbd") {
            xpbd_model_ = spike::build_xpbd(scene.model, spike::Fabric{});
            if (solver == "gpu") {
                gpu_xpbd_ = std::make_unique<spike::GpuXpbd>(*gpu, scene.model, xpbd_model_);
            } else {
                cpu_xpbd_ = std::make_unique<spike::CpuXpbd>(scene.model, xpbd_model_);
            }
        } else if (solver == "gpu") {
            gpu_vbd_ = std::make_unique<GpuVbd>(*gpu, scene.model);
        } else if (solver == "cpu64") {
            cpu_vbd64_ = std::make_unique<spike::CpuVbd64>(scene.model);
        } else {
            cpu_vbd_ = std::make_unique<CpuVbd>(scene.model);
        }
    }
    void step(const StepSettings& s) {
        if (cpu_vbd_) {
            cpu_vbd_->step(s);
        } else if (cpu_vbd64_) {
            cpu_vbd64_->step(s);
        } else if (cpu_xpbd_) {
            cpu_xpbd_->step(s);
        } else if (gpu_vbd_) {
            gpu_vbd_->step(s);
        } else {
            gpu_xpbd_->step(s);
        }
    }
    bool read(State& out, std::string& error) {
        if (cpu_vbd_) {
            out = cpu_vbd_->state();
            return true;
        }
        if (cpu_vbd64_) { // diagnostics run in float
            const auto& s = cpu_vbd64_->state();
            out.x.resize(s.x.size());
            out.v.resize(s.v.size());
            out.a_prev.resize(s.a_prev.size());
            for (std::size_t i = 0; i < s.x.size(); ++i) {
                out.x[i] = spike::convert<float>(s.x[i]);
                out.v[i] = spike::convert<float>(s.v[i]);
                out.a_prev[i] = spike::convert<float>(s.a_prev[i]);
            }
            return true;
        }
        if (cpu_xpbd_) {
            out = cpu_xpbd_->state();
            return true;
        }
        return gpu_vbd_ ? gpu_vbd_->read(out, error) : gpu_xpbd_->read(out, error);
    }

private:
    spike::XpbdModel xpbd_model_;
    std::unique_ptr<CpuVbd> cpu_vbd_;
    std::unique_ptr<spike::CpuVbd64> cpu_vbd64_;
    std::unique_ptr<spike::CpuXpbd> cpu_xpbd_;
    std::unique_ptr<GpuVbd> gpu_vbd_;
    std::unique_ptr<spike::GpuXpbd> gpu_xpbd_;
};

int init_gpu(fuail::render::Gpu& gpu) {
    std::string error;
    fuail::render::GpuOptions options;
    options.allow_fallback_adapter = true;
    const auto status = gpu.init(options, error);
    if (status == fuail::render::GpuStatus::no_adapter) {
        std::printf("SKIP: no GPU adapter: %s\n", error.c_str());
        return skip_exit_code;
    }
    if (status != fuail::render::GpuStatus::ok) {
        std::fprintf(stderr, "FAIL: device creation: %s\n", error.c_str());
        return EXIT_FAILURE;
    }
    std::printf("adapter: %s\n", gpu.adapter_name().c_str());
    return EXIT_SUCCESS;
}

struct CantileverResult {
    bool settled = false;
    bool finite = true;
    bool creeping = false; // Spike A2: tip drop moved 1% or more in the 5 s after settling
    double time = 0, drop = 0, settle_drop = 0, c_eff = 0, error_pct = 0, wall = 0;
};

double tip_drop(const Scene& scene, const State& state) {
    double drop = 0;
    for (const std::uint32_t i : scene.tip) {
        drop -= state.x[i].z - scene.model.rest_positions[i].z;
    }
    return drop / static_cast<double>(scene.tip.size());
}

// --offset m moves the cantilever away from the origin, which coarsens float32 spacing (Spike
// A2's precision check).
Scene offset_cantilever(float cell, float offset) {
    Scene scene = spike::cantilever(cell, g_stretch_scale);
    for (spike::Vec3& p : scene.model.rest_positions) {
        p = p + spike::Vec3{offset, offset, offset};
    }
    return scene;
}
float g_offset = 0;

const char* init_name(spike::Init init) {
    switch (init) {
    case spike::Init::inertia:
        return "inertia";
    case spike::Init::previous:
        return "previous";
    case spike::Init::adaptive:
        return "adaptive";
    }
    return "?";
}

CantileverResult run_cantilever(float cell, const StepSettings& s, const std::string& solver,
                                const std::string& method,
                                fuail::render::Gpu* gpu, double max_time) {
    const Scene scene = offset_cantilever(cell, g_offset);
    Runner runner(scene, solver, method, gpu);
    CantileverResult r;
    int quiet = 0;
    State state;
    std::string error;
    const auto start = std::chrono::steady_clock::now();
    const int max_frames = static_cast<int>(max_time / s.frame_dt);
    for (int frame = 1; frame <= max_frames; ++frame) {
        runner.step(s);
        if (!runner.read(state, error)) {
            std::fprintf(stderr, "FAIL: %s\n", error.c_str());
            r.finite = false;
            return r;
        }
        r.time = frame * s.frame_dt;
        if (!spike::all_finite(state.x)) {
            r.finite = false;
            break;
        }
        quiet = spike::max_speed(scene.model, state.v) < 1e-4F ? quiet + 1 : 0;
        if (g_trace && frame % 15 == 0) {
            // Total energy: elastic + gravity + kinetic. With damping it may only fall.
            double kinetic = 0;
            double potential = 0;
            float max_theta = 0;
            for (std::size_t i = 0; i < state.x.size(); ++i) {
                kinetic += 0.5 * scene.model.mass[i] * spike::dot(state.v[i], state.v[i]);
                potential += scene.model.mass[i] * scene.model.gravity * state.x[i].z;
            }
            for (const spike::Hinge& h : scene.model.hinges) {
                max_theta = std::max(
                    max_theta, std::abs(spike::hinge_angle<float>({state.x[h.v[0]], state.x[h.v[1]],
                                                            state.x[h.v[2]], state.x[h.v[3]]},
                                                           nullptr)));
            }
            const double elastic = spike::elastic_energy(scene.model, state.x);
            double tip = 0;
            for (const std::uint32_t i : scene.tip) {
                tip -= state.x[i].z;
            }
            std::printf("trace t=%.2f E=%.4e elastic=%.4e kinetic=%.3e speed=%.4f drop=%.2fmm "
                        "max_theta=%.1fdeg strain=%.3f%%\n",
                        r.time, elastic + potential + kinetic, elastic, kinetic,
                        spike::max_speed(scene.model, state.v),
                        1e3 * tip / static_cast<double>(scene.tip.size()), max_theta * 57.2958,
                        100.0 * spike::max_edge_strain(scene.model, state.x));
        }
        if (quiet >= 30) {
            r.settled = true;
            break;
        }
    }
    r.drop = tip_drop(scene, state);
    r.settle_drop = r.drop;
    if (r.settled) {
        // Spike A2 creep check: 5 s more; the drop must move by less than 1% of itself.
        const int extra = static_cast<int>(5.0 / s.frame_dt);
        for (int frame = 1; frame <= extra && r.finite; ++frame) {
            runner.step(s);
            if (!runner.read(state, error)) {
                std::fprintf(stderr, "FAIL: %s\n", error.c_str());
                r.finite = false;
                return r;
            }
            r.finite = spike::all_finite(state.x);
        }
        r.time += extra * s.frame_dt;
        r.drop = tip_drop(scene, state);
        r.creeping = !r.finite || std::abs(r.drop - r.settle_drop) >= 0.01 * r.settle_drop;
    }
    r.wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    const spike::Fabric fabric;
    const double c = spike::bending_length(fabric.bending_warp, fabric.density);
    if (r.finite && r.drop > 0) {
        r.c_eff = spike::elastica_bending_length(scene.overhang, r.drop);
        r.error_pct = 100.0 * (r.c_eff / c - 1.0);
    }
    return r;
}

void print_cantilever(float cell, const StepSettings& s, const CantileverResult& r) {
    const spike::Fabric fabric;
    const Scene scene = spike::cantilever(cell, g_stretch_scale);
    const double c = spike::bending_length(fabric.bending_warp, fabric.density);
    const double ref = spike::elastica_drop(scene.overhang / c) * scene.overhang;
    const bool pass = r.settled && !r.creeping && std::abs(r.error_pct) <= 10.0;
    const unsigned patches = s.patch > 0 ? spike::make_patches(scene.model, s.patch).count : 0;
    std::printf("cantilever cell=%.2fmm S=%d N=%d init=%s rho=%g jacobi=%s gamma=%g patch=%d "
                "patches=%u settled=%s creeping=%s t=%.2fs settle_drop=%.2fmm drop=%.2fmm "
                "ref=%.2fmm c_eff=%.2fmm c=%.2fmm error=%+.1f%% pass=%s wall=%.1fs\n",
                cell * 1e3, s.substeps, s.iterations, init_name(s.init), s.chebyshev_rho,
                s.jacobi ? "yes" : "no", s.gamma, s.patch, patches,
                r.settled ? "yes" : (r.finite ? "no" : "NaN"), r.creeping ? "yes" : "no", r.time,
                r.settle_drop * 1e3, r.drop * 1e3, ref * 1e3, r.c_eff * 1e3, c * 1e3, r.error_pct,
                pass ? "yes" : "no", r.wall);
}

int command_cantilever(const Args& args, fuail::render::Gpu* gpu) {
    const auto cell = static_cast<float>(args.number("cell", 0.0025));
    const StepSettings s = settings_from(args);
    const CantileverResult r =
        run_cantilever(cell, s, args.get("solver", "cpu"), args.get("method", "vbd"), gpu,
                       args.number("max-time", 60));
    print_cantilever(cell, s, r);
    return r.finite ? EXIT_SUCCESS : EXIT_FAILURE;
}

// Spike A2: the cantilever's static equilibrium by L-BFGS on the total potential in double
// precision, independent of VBD. The reference for how far a VBD run is from the model's own
// answer.
// LESSON-TEST-003: separate solver, discretisation and scene error before blaming the solver.
int command_static(const Args& args) {
    using spike::Vec3d;
    const auto cell = static_cast<float>(args.number("cell", 0.0025));
    const Scene scene = offset_cantilever(cell, 0);
    const spike::Model& model = scene.model;
    const std::size_t n = model.vertex_count();
    const double g = model.gravity;
    std::vector<Vec3d> x(n);
    for (std::size_t i = 0; i < n; ++i) {
        x[i] = spike::convert<double>(model.rest_positions[i]);
    }
    auto energy = [&](const std::vector<Vec3d>& p) {
        double e = spike::elastic_energy(model, p);
        for (std::size_t i = 0; i < n; ++i) {
            e += model.mass[i] * g * p[i].z;
        }
        return e;
    };
    auto gradient = [&](const std::vector<Vec3d>& p, std::vector<double>& out) {
        out.assign(3 * n, 0.0);
        for (std::uint32_t i = 0; i < n; ++i) {
            if (model.mass[i] == 0) {
                continue;
            }
            Vec3d grad{0, 0, model.mass[i] * g};
            spike::S3<double> unused;
            spike::accumulate_vertex(model, p, i, grad, unused);
            out[3 * i] = grad.x;
            out[3 * i + 1] = grad.y;
            out[3 * i + 2] = grad.z;
        }
    };
    auto moved = [&](const std::vector<Vec3d>& p, const std::vector<double>& d, double t) {
        std::vector<Vec3d> q = p;
        for (std::size_t i = 0; i < n; ++i) {
            q[i] = q[i] + t * Vec3d{d[3 * i], d[3 * i + 1], d[3 * i + 2]};
        }
        return q;
    };
    auto dotv = [](const std::vector<double>& a, const std::vector<double>& b) {
        double s = 0;
        for (std::size_t i = 0; i < a.size(); ++i) {
            s += a[i] * b[i];
        }
        return s;
    };
    // Residual measure: largest net force on a free vertex over that vertex's weight.
    auto residual = [&](const std::vector<double>& gr) {
        double worst = 0;
        for (std::size_t i = 0; i < n; ++i) {
            if (model.mass[i] > 0) {
                const double f = std::sqrt(gr[3 * i] * gr[3 * i] + gr[3 * i + 1] * gr[3 * i + 1] +
                                           gr[3 * i + 2] * gr[3 * i + 2]);
                worst = std::max(worst, f / (model.mass[i] * g));
            }
        }
        return worst;
    };
    const int history = 30;
    std::vector<std::vector<double>> s_hist, y_hist;
    std::vector<double> grad;
    gradient(x, grad);
    double e = energy(x);
    const int max_iterations = static_cast<int>(args.number("max-iterations", 200000));
    const double tolerance = args.number("tolerance", 1e-6);
    int it = 0;
    for (; it < max_iterations && residual(grad) > tolerance; ++it) {
        // Two-loop recursion.
        std::vector<double> q = grad;
        std::vector<double> alpha(s_hist.size());
        for (int k = static_cast<int>(s_hist.size()) - 1; k >= 0; --k) {
            alpha[k] = dotv(s_hist[k], q) / dotv(y_hist[k], s_hist[k]);
            for (std::size_t j = 0; j < q.size(); ++j) {
                q[j] -= alpha[k] * y_hist[k][j];
            }
        }
        const double gamma = s_hist.empty() ? 1e-3 / std::sqrt(dotv(grad, grad))
                                            : dotv(s_hist.back(), y_hist.back()) /
                                                  dotv(y_hist.back(), y_hist.back());
        for (double& v : q) {
            v *= gamma;
        }
        for (std::size_t k = 0; k < s_hist.size(); ++k) {
            const double beta = dotv(y_hist[k], q) / dotv(y_hist[k], s_hist[k]);
            for (std::size_t j = 0; j < q.size(); ++j) {
                q[j] += (alpha[k] - beta) * s_hist[k][j];
            }
        }
        for (double& v : q) {
            v = -v;
        }
        double slope = dotv(grad, q);
        if (slope >= 0) { // not a descent direction: restart from steepest descent
            s_hist.clear();
            y_hist.clear();
            q = grad;
            const double scale = -1e-3 / std::sqrt(dotv(grad, grad));
            for (double& v : q) {
                v *= scale;
            }
            slope = dotv(grad, q);
        }
        double t = 1;
        std::vector<Vec3d> next;
        double e_next = 0;
        for (int tries = 0; tries < 60; ++tries, t *= 0.5) {
            next = moved(x, q, t);
            e_next = energy(next);
            if (e_next <= e + 1e-4 * t * slope) {
                break;
            }
        }
        if (!(e_next < e)) {
            break; // no progress possible at double precision
        }
        std::vector<double> grad_next;
        gradient(next, grad_next);
        std::vector<double> s(3 * n), y(3 * n);
        for (std::size_t j = 0; j < 3 * n; ++j) {
            s[j] = t * q[j];
            y[j] = grad_next[j] - grad[j];
        }
        if (dotv(s, y) > 0) {
            s_hist.push_back(std::move(s));
            y_hist.push_back(std::move(y));
            if (static_cast<int>(s_hist.size()) > history) {
                s_hist.erase(s_hist.begin());
                y_hist.erase(y_hist.begin());
            }
        }
        x = std::move(next);
        e = e_next;
        grad = std::move(grad_next);
    }
    double drop = 0;
    for (const std::uint32_t i : scene.tip) {
        drop -= x[i].z;
    }
    drop /= static_cast<double>(scene.tip.size());
    const spike::Fabric fabric;
    const double c = spike::bending_length(fabric.bending_warp, fabric.density);
    const double c_eff = spike::elastica_bending_length(scene.overhang, drop);
    std::printf("static cell=%.2fmm iterations=%d residual=%.2e energy=%.9e drop=%.3fmm "
                "c_eff=%.2fmm error=%+.1f%%\n",
                cell * 1e3, it, residual(grad), e, drop * 1e3, c_eff * 1e3,
                100.0 * (c_eff / c - 1.0));
    return EXIT_SUCCESS;
}

// A comma-separated list option, e.g. --rhos 0.9,0.95.
std::vector<float> list_option(const Args& args, const std::string& key, const std::string& fallback) {
    std::vector<float> values;
    std::stringstream list(args.get(key, fallback));
    std::string item;
    while (std::getline(list, item, ',')) {
        values.push_back(std::stof(item));
    }
    return values;
}

int command_sweep(const Args& args, fuail::render::Gpu* gpu) {
    const auto cell = static_cast<float>(args.number("cell", 0.0025));
    StepSettings s = settings_from(args);
    // Values crossed with S x N; each defaults to the single setting.
    const std::vector<float> rhos = list_option(args, "rhos", std::to_string(s.chebyshev_rho));
    const std::vector<float> gammas = list_option(args, "gammas", std::to_string(s.gamma));
    const std::vector<float> iteration_list = list_option(args, "iteration-list", "5,10,20");
    const std::vector<float> patch_list = list_option(args, "patches", std::to_string(s.patch));
    for (const float patch : patch_list) {
        for (const float gamma : gammas) {
            for (const float rho : rhos) {
                for (const int substeps : {1, 2, 5, 10}) {
                    for (const float iterations : iteration_list) {
                        s.substeps = substeps;
                        s.iterations = static_cast<int>(iterations);
                        s.chebyshev_rho = rho;
                        s.gamma = gamma;
                        s.patch = static_cast<int>(patch);
                        const CantileverResult r = run_cantilever(
                            cell, s, args.get("solver", "cpu"), args.get("method", "vbd"), gpu,
                            args.number("max-time", 60));
                        print_cantilever(cell, s, r);
                        std::fflush(stdout);
                    }
                }
            }
        }
    }
    return EXIT_SUCCESS;
}

int command_drape(const Args& args, fuail::render::Gpu* gpu) {
    const int n = static_cast<int>(args.number("n", 173));
    const int frames = static_cast<int>(args.number("frames", 300));
    const StepSettings s = settings_from(args);
    const Scene scene = spike::drape(n);
    Runner runner(scene, args.get("solver", "cpu"), args.get("method", "vbd"), gpu);
    const bool verbose = args.get("verbose", "no") == "yes";
    State state;
    std::string error;
    double worst_strain = 0;
    bool finite = true;
    for (int frame = 1; frame <= frames && finite; ++frame) {
        runner.step(s);
        if (frame % 10 != 0 && frame != frames) {
            continue;
        }
        if (!runner.read(state, error)) {
            std::fprintf(stderr, "FAIL: %s\n", error.c_str());
            return EXIT_FAILURE;
        }
        finite = spike::all_finite(state.x);
        const double strain = spike::max_edge_strain(scene.model, state.x);
        worst_strain = std::max(worst_strain, strain);
        if (verbose) {
            std::printf("drape n=%d frame=%d finite=%s max_strain=%.2f%% max_penetration=%.2fmm "
                        "max_speed=%.3fm/s\n",
                        n, frame, finite ? "yes" : "no", 100.0 * strain,
                        1e3 * spike::max_penetration(scene.model, state.x),
                        spike::max_speed(scene.model, state.v));
        }
    }
    const double penetration = finite ? spike::max_penetration(scene.model, state.x) : 0;
    const bool stable = finite && worst_strain <= 0.10 && penetration <= 1e-3;
    std::printf("drape-summary method=%s solver=%s vertices=%zu S=%d N=%d rho=%g jacobi=%s gamma=%g "
                "patch=%d frames=%d finite=%s worst_strain=%.2f%% end_penetration=%.2fmm "
                "stable=%s\n",
                args.get("method", "vbd").c_str(), args.get("solver", "cpu").c_str(),
                scene.model.vertex_count(), s.substeps, s.iterations, s.chebyshev_rho,
                s.jacobi ? "yes" : "no", s.gamma, s.patch, frames,
                finite ? "yes" : "no", 100.0 * worst_strain, 1e3 * penetration,
                stable ? "yes" : "no");
    std::fflush(stdout);
    return finite ? EXIT_SUCCESS : EXIT_FAILURE;
}

int command_bench(const Args& args, fuail::render::Gpu& gpu) {
    const StepSettings s = settings_from(args);
    std::stringstream sizes(args.get("sizes", "100,173,316"));
    std::string item;
    while (std::getline(sizes, item, ',')) {
        const int n = std::stoi(item);
        const Scene scene = spike::drape(n);
        const std::string method = args.get("method", "vbd");
        const spike::XpbdModel xpbd =
            method == "xpbd" ? spike::build_xpbd(scene.model, spike::Fabric{}) : spike::XpbdModel{};
        std::unique_ptr<spike::GpuSolver> owned;
        if (method == "xpbd") {
            owned = std::make_unique<spike::GpuXpbd>(gpu, scene.model, xpbd);
        } else {
            owned = std::make_unique<GpuVbd>(gpu, scene.model);
        }
        spike::GpuSolver& solver = *owned;
        std::string error;
        const int warmup = static_cast<int>(args.number("warmup", 30));
        for (int frame = 0; frame < warmup; ++frame) { // fall onto the colliders first
            solver.step(s);
        }
        if (!solver.finish(error)) {
            std::fprintf(stderr, "FAIL: %s\n", error.c_str());
            return EXIT_FAILURE;
        }
        const int timed = static_cast<int>(args.number("timed", 60));
        double worst = 0;
        double encode = 0; // CPU time to encode and submit, which a real app overlaps with the GPU
        const auto start = std::chrono::steady_clock::now();
        for (int frame = 0; frame < timed; ++frame) {
            const auto t0 = std::chrono::steady_clock::now();
            solver.step(s);
            encode += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (!solver.finish(error)) {
                std::fprintf(stderr, "FAIL: %s\n", error.c_str());
                return EXIT_FAILURE;
            }
            worst = std::max(
                worst, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        }
        const double mean =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() / timed;
        std::printf("bench %s vertices=%zu colors=%zu S=%d N=%d rho=%g jacobi=%s gamma=%g "
                    "patch=%d dispatches=%zu mean=%.2fms worst=%.2fms encode=%.2fms\n",
                    method.c_str(), scene.model.vertex_count(), solver.colors(), s.substeps,
                    s.iterations, s.chebyshev_rho, s.jacobi ? "yes" : "no", s.gamma, s.patch,
                    solver.dispatches_per_frame(s), mean * 1e3,
                    worst * 1e3, encode / timed * 1e3);
        std::fflush(stdout);
    }
    return EXIT_SUCCESS;
}

int command_parity(const Args& args, fuail::render::Gpu& gpu) {
    const int n = static_cast<int>(args.number("n", 40));
    const int frames = static_cast<int>(args.number("frames", 30));
    const StepSettings s = settings_from(args);
    // The drape is a symmetric sheet landing on a sphere: it amplifies 1 µm to centimetres within
    // 20 frames (see --against), so parity over many frames is checked on the cantilever.
    const std::string scene_name = args.get("scene", "drape");
    const Scene scene = scene_name == "cantilever"
                            ? spike::cantilever(static_cast<float>(args.number("cell", 0.005)))
                            : spike::drape(n);
    CpuVbd cpu(scene.model);
    // LESSON-TEST-002: measure the scene's own amplification before trusting a tolerance.
    // --against cpu-perturbed: compare with a second CPU run whose start is nudged by up to
    // 1 micrometre, to measure how fast the scene itself amplifies rounding differences.
    const bool perturbed = args.get("against", "gpu") == "cpu-perturbed";
    State g;
    std::string error;
    if (perturbed) {
        CpuVbd other(scene.model);
        for (std::size_t i = 0; i < other.state().x.size(); ++i) {
            other.state().x[i].z += 1e-6F * std::sin(static_cast<float>(i));
        }
        for (int frame = 0; frame < frames; ++frame) {
            cpu.step(s);
            other.step(s);
        }
        g = other.state();
    } else {
        GpuVbd gpu_solver(gpu, scene.model);
        for (int frame = 0; frame < frames; ++frame) {
            cpu.step(s);
            gpu_solver.step(s);
        }
        if (!gpu_solver.read(g, error)) {
            std::fprintf(stderr, "FAIL: %s\n", error.c_str());
            return EXIT_FAILURE;
        }
    }
    double sum = 0;
    double worst = 0;
    double travel = 0;
    for (std::size_t i = 0; i < g.x.size(); ++i) {
        const double d = spike::length(g.x[i] - cpu.state().x[i]);
        sum += d;
        worst = std::max(worst, d);
        travel = std::max(travel, static_cast<double>(
                                      spike::length(cpu.state().x[i] - scene.model.rest_positions[i])));
    }
    const double mean = sum / static_cast<double>(g.x.size());
    std::printf("parity scene=%s vertices=%zu frames=%d mean=%.4fmm max=%.4fmm (max travel %.1fmm)\n",
                scene_name.c_str(), g.x.size(), frames, mean * 1e3, worst * 1e3, travel * 1e3);
    if (mean > 1e-4) {
        std::fprintf(stderr, "FAIL: GPU and CPU differ by more than 0.1 mm on average\n");
        return EXIT_FAILURE;
    }
    std::printf("PASS\n");
    return EXIT_SUCCESS;
}

} // namespace

int main(int argc, char** argv) {
    Args args;
    if (argc < 2) {
        std::fprintf(stderr, "usage: spike-a <cantilever|sweep|drape|bench|parity> [--key value]\n");
        return EXIT_FAILURE;
    }
    args.command = argv[1];
    for (int i = 2; i + 1 < argc; i += 2) {
        std::string key = argv[i];
        if (key.rfind("--", 0) != 0) {
            std::fprintf(stderr, "unexpected argument %s\n", key.c_str());
            return EXIT_FAILURE;
        }
        args.options[key.substr(2)] = argv[i + 1];
    }

    g_trace = args.get("trace", "no") == "yes";
    g_stretch_scale = static_cast<float>(args.number("stretch-scale", 1.0));
    g_offset = static_cast<float>(args.number("offset", 0.0));
    const bool needs_gpu = args.command == "bench" || args.command == "parity" ||
                           args.get("solver", "cpu") == "gpu";
    fuail::render::Gpu gpu;
    if (needs_gpu) {
        if (const int code = init_gpu(gpu); code != EXIT_SUCCESS) {
            return code;
        }
    }
    if (args.command == "cantilever") {
        return command_cantilever(args, &gpu);
    }
    if (args.command == "static") {
        return command_static(args);
    }
    if (args.command == "sweep") {
        return command_sweep(args, &gpu);
    }
    if (args.command == "drape") {
        return command_drape(args, &gpu);
    }
    if (args.command == "bench") {
        return command_bench(args, gpu);
    }
    if (args.command == "parity") {
        return command_parity(args, gpu);
    }
    std::fprintf(stderr, "unknown command %s\n", args.command.c_str());
    return EXIT_FAILURE;
}
