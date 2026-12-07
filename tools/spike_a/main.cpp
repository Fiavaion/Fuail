// Spike A driver. Commands:
//   cantilever [--solver cpu|gpu] [--cell m] [--substeps S] [--iterations N] [--init mode] [--max-time s]
//   sweep      [--solver cpu|gpu] [--cell m] [--init mode]   cantilever over S x N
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
        } else {
            cpu_vbd_ = std::make_unique<CpuVbd>(scene.model);
        }
    }
    void step(const StepSettings& s) {
        if (cpu_vbd_) {
            cpu_vbd_->step(s);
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
        if (cpu_xpbd_) {
            out = cpu_xpbd_->state();
            return true;
        }
        return gpu_vbd_ ? gpu_vbd_->read(out, error) : gpu_xpbd_->read(out, error);
    }

private:
    spike::XpbdModel xpbd_model_;
    std::unique_ptr<CpuVbd> cpu_vbd_;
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
    double time = 0, drop = 0, c_eff = 0, error_pct = 0, wall = 0;
};

CantileverResult run_cantilever(float cell, const StepSettings& s, const std::string& solver,
                                const std::string& method,
                                fuail::render::Gpu* gpu, double max_time) {
    const Scene scene = spike::cantilever(cell, g_stretch_scale);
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
                    max_theta, std::abs(spike::hinge_angle({state.x[h.v[0]], state.x[h.v[1]],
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
    r.wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    for (const std::uint32_t i : scene.tip) {
        r.drop -= state.x[i].z;
    }
    r.drop /= static_cast<double>(scene.tip.size());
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
    std::printf("cantilever cell=%.2fmm S=%d N=%d settled=%s t=%.2fs drop=%.2fmm ref=%.2fmm "
                "c_eff=%.2fmm c=%.2fmm error=%+.1f%% wall=%.1fs\n",
                cell * 1e3, s.substeps, s.iterations, r.settled ? "yes" : (r.finite ? "no" : "NaN"),
                r.time, r.drop * 1e3, ref * 1e3, r.c_eff * 1e3, c * 1e3, r.error_pct, r.wall);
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

int command_sweep(const Args& args, fuail::render::Gpu* gpu) {
    const auto cell = static_cast<float>(args.number("cell", 0.0025));
    StepSettings s = settings_from(args);
    for (const int substeps : {1, 2, 5, 10}) {
        for (const int iterations : {5, 10, 20}) {
            s.substeps = substeps;
            s.iterations = iterations;
            const CantileverResult r = run_cantilever(cell, s, args.get("solver", "cpu"), args.get("method", "vbd"), gpu,
                                                      args.number("max-time", 60));
            print_cantilever(cell, s, r);
            std::fflush(stdout);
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
    std::printf("drape-summary method=%s solver=%s vertices=%zu S=%d N=%d frames=%d finite=%s "
                "worst_strain=%.2f%% end_penetration=%.2fmm stable=%s\n",
                args.get("method", "vbd").c_str(), args.get("solver", "cpu").c_str(),
                scene.model.vertex_count(), s.substeps, s.iterations, frames,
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
        const auto start = std::chrono::steady_clock::now();
        for (int frame = 0; frame < timed; ++frame) {
            const auto t0 = std::chrono::steady_clock::now();
            solver.step(s);
            if (!solver.finish(error)) {
                std::fprintf(stderr, "FAIL: %s\n", error.c_str());
                return EXIT_FAILURE;
            }
            worst = std::max(
                worst, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        }
        const double mean =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() / timed;
        std::printf("bench %s vertices=%zu colors=%zu S=%d N=%d dispatches=%zu "
                    "mean=%.2fms worst=%.2fms\n",
                    method.c_str(), scene.model.vertex_count(), solver.colors(), s.substeps,
                    s.iterations, solver.dispatches_per_frame(s), mean * 1e3, worst * 1e3);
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
