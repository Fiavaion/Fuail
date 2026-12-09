// The CPU cloth solver (D5, ADR 0004, NFR-QUAL-03): implicit Euler minimised by Vertex Block
// Descent, Gauss-Seidel over a colouring, with optional Chebyshev acceleration (Spike A2) and a
// backtracking line search on each vertex step, in the garment-local frame.
//
// The state and all arithmetic are double precision. In float32, rounding each position to its
// last bit kicked the velocity by that bit over the substep, every substep: a settled 20 mm poplin
// cantilever kept ringing at 0.1 mm/s, and a hundredfold faster 8 m from the origin. In double it
// comes to rest.
//
// Each step starts from the position the velocity carries the cloth to, x + h v, not from the
// previous position (ADR 0004): Gauss-Seidel moves a stiff sheet's near-rigid motions (a sheet
// swinging from a pin) only by the inertia term, so from the previous position a pinned calico
// sheet barely moved, while carrying the velocity forward keeps the motion it has. A piece whose
// incremental potential is higher there than at x (cloth driven against its pins or its strain
// limit) starts nearer x instead.
//
// Each iteration starts with a body step: every connected piece of cloth without a frozen vertex
// takes the rigid motion that best lowers the incremental potential. Vertex by vertex, motion in a
// membrane's own plane (falling or swinging upright) is all but locked; the body step carries it.
//
// Vertices joined by sewing pairs are solved together as one node: a node first moves all its
// vertices by the step that minimises the energy for a common translation (the sewing springs do
// not change under it), then solves each vertex in turn. A zero-length sewing spring is far stiffer
// than the cloth's bending, so vertex by vertex alone a seam would barely move out of plane.
// Nodes of one colour share no element, so each colour runs in parallel over fixed ranges of
// nodes; a node's result reads only nodes of other colours, so it depends neither on thread timing
// nor on the thread count.
#include "body.hpp"
#include "elements.hpp"

#include <fuail/core/sim.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <variant>
#include <vector>

#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#endif

namespace fuail::sim {
namespace {

using V = detail::V3<double>;
using S = detail::S3<double>;
using B = detail::Block<double>;

V to_v(Vec3f a) {
    return {a.x, a.y, a.z};
}

// Tells the core it is spinning on a shared value.
void spin_pause() {
#if defined(_M_X64) || defined(__x86_64__)
    _mm_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("yield");
#endif
}

// A reusable barrier for the solver's phases, which last microseconds: a waiter spins on the
// generation for a while before it sleeps, so a busy machine still gets its cores back. In place of
// std::barrier it made Normal frames of 3k and 10k vertices on 8 threads 15 to 20% faster.
class Barrier {
public:
    explicit Barrier(unsigned count) : count_(count) {}

    void arrive_and_wait() {
        const std::uint32_t generation = generation_.load(std::memory_order_acquire);
        if (arrived_.fetch_add(1, std::memory_order_acq_rel) + 1 == count_) {
            arrived_.store(0, std::memory_order_relaxed);
            generation_.store(generation + 1, std::memory_order_release);
            generation_.notify_all();
            return;
        }
        for (int spin = 0; spin < spin_limit; ++spin) {
            if (generation_.load(std::memory_order_acquire) != generation) {
                return;
            }
            spin_pause();
        }
        while (generation_.load(std::memory_order_acquire) == generation) {
            generation_.wait(generation, std::memory_order_acquire);
        }
    }

private:
    static constexpr int spin_limit = 2000; // pauses: tens of microseconds
    const unsigned count_ = 1;
    std::atomic<unsigned> arrived_{0};
    std::atomic<std::uint32_t> generation_{0};
};

// A fixed set of threads that run one job together, with a barrier between its phases.
class Workers {
public:
    explicit Workers(unsigned count) : barrier_(count) {
        for (unsigned i = 1; i < count; ++i) {
            threads_.emplace_back([this, i] { loop(i); });
        }
    }
    Workers(const Workers&) = delete;
    Workers& operator=(const Workers&) = delete;
    Workers(Workers&&) = delete;
    Workers& operator=(Workers&&) = delete;
    ~Workers() {
        {
            const std::lock_guard lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        for (std::thread& t : threads_) {
            t.join();
        }
    }

    [[nodiscard]] unsigned count() const { return static_cast<unsigned>(threads_.size()) + 1; }

    // Runs job(index) on every worker, index 0 on the caller, and returns when all are done.
    void run(const std::function<void(unsigned)>& job) {
        if (threads_.empty()) {
            job(0);
            return;
        }
        {
            const std::lock_guard lock(mutex_);
            job_ = &job;
            ++generation_;
        }
        wake_.notify_all();
        job(0);
        barrier_.arrive_and_wait();
    }

    // Inside a job: waits until every worker has arrived.
    void sync() {
        if (!threads_.empty()) {
            barrier_.arrive_and_wait();
        }
    }

private:
    void loop(unsigned index) {
        std::uint64_t seen = 0;
        for (;;) {
            const std::function<void(unsigned)>* job = nullptr;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return stop_ || generation_ != seen; });
                if (stop_) {
                    return;
                }
                seen = generation_;
                job = job_;
            }
            (*job)(index);
            barrier_.arrive_and_wait();
        }
    }

    std::vector<std::thread> threads_;
    Barrier barrier_;
    std::mutex mutex_;
    std::condition_variable wake_;
    const std::function<void(unsigned)>* job_ = nullptr;
    std::uint64_t generation_ = 0;
    bool stop_ = false;
};

// The thread count for threads = 0 (docs/formats/simulation.md): one per vertices_per_thread
// vertices, at most half the hardware threads (about one per core, leaving the SMT siblings to the
// app and the rest of the machine) and at most 8. Measured at the Normal setting on an 8-core,
// 16-thread laptop: 114 vertices ran as fast on 4 threads as on 8, 270 and more fastest on 8; all
// 16 ran 1.3 to 10 times slower than 8, since a descheduled worker holds up every barrier.
constexpr unsigned vertices_per_thread = 32;
constexpr unsigned most_threads = 8;

unsigned default_threads(std::size_t vertices) {
    const unsigned cores = std::max(1U, std::thread::hardware_concurrency() / 2);
    const auto wanted =
        static_cast<unsigned>(std::min<std::size_t>(vertices / vertices_per_thread, most_threads));
    return std::clamp(wanted, 1U, std::min(cores, most_threads));
}

// The share of [0, n) that worker t of `count` handles.
std::pair<std::size_t, std::size_t> chunk(std::size_t n, unsigned t, unsigned count) {
    return {n * t / count, n * (t + 1) / count};
}

enum class Kind : std::uint8_t { triangle, hinge, sewing, spring };

struct Incidence {
    std::uint32_t element = 0;
    std::uint32_t local = 0; // the vertex's place in the element
    Kind kind = Kind::triangle;
};

// A pin or a tack: 0.5 k |sum_j c_j x_j - target|² over its terms.
struct Term {
    std::uint32_t vertex = 0;
    double coefficient = 0.0;
};
struct PointSpring {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    double stiffness = 0.0;
    V target{};
};

// A connected piece of cloth: its vertices and the elements whose energy it carries.
struct Body {
    std::uint32_t first_vertex = 0;
    std::uint32_t last_vertex = 0;
    std::uint32_t first_element = 0;
    std::uint32_t last_element = 0;
    std::uint32_t first_spring = 0; // its pins and tacks, in body_springs_
    std::uint32_t last_spring = 0;
    bool movable = true; // false when it holds a frozen vertex
};

// A body step's motion, dx_i = translation + rotation x (x_i - centre).
struct RigidMotion {
    V translation{};
    V rotation{};
    V centre{};
    bool found = false;
};

// A vertex step shorter than this, m, is taken whole without the line search: 0.2% of the finest
// particle distance (5 mm), where the energy is as near quadratic as the Newton step assumes.
// Settling cloth takes almost only such steps, and the line search's two energy evaluations were
// 70% of a cantilever's run time.
constexpr double whole_step_m = 1e-5;

struct LocalPlane {
    V normal{};
    double offset = 0.0;
};

struct LocalSphere {
    V centre{};
    double radius = 0.0;
};

// The smallest friction smoothing speed eps_v, m/s: friction needs eps_v h above 0.
constexpr double min_friction_speed = 1e-6;

class CpuSolver final : public ISolver {
public:
    explicit CpuSolver(const CpuSolverOptions& options) : options_(options) {}

    void build(const SimMesh& mesh, const ElementParams& params,
               const ConstraintSet& constraints) override {
        const std::size_t n = mesh.positions.size();
        if (params.triangles.size() != mesh.triangles.size() ||
            params.hinges.size() != mesh.hinges.size() || params.vertices.size() != n) {
            throw std::invalid_argument("sim: element parameters do not match the mesh");
        }
        mesh_ = mesh;
        params_ = params;
        x_.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            x_[i] = to_v(mesh.positions[i]);
        }
        v_.assign(n, V{});
        x_prev_ = x_;
        mu_lambda_.assign(n, 0.0);
        drag_.assign(mesh.triangles.size(), 0.0);
        drag_normal_.assign(mesh.triangles.size(), V{});
        friction_normal_.assign(n, V{});
        y_ = x_;
        km1_ = x_;
        km2_ = x_;
        simulated_ = 0.0;
        unsigned threads = options_.threads;
        if (threads == 0) {
            threads = default_threads(n);
        }
        if (!workers_ || workers_->count() != threads) {
            workers_ = std::make_unique<Workers>(threads);
        }
        largest_change_.assign(threads, 0.0);
        set_colliders_local();
        updateConstraints(constraints);
    }

    void updateParams(std::span<const ElementParamPatch> patches) override {
        for (const ElementParamPatch& patch : patches) {
            std::visit(
                [this](const auto& p) {
                    using P = std::decay_t<decltype(p)>;
                    if constexpr (std::is_same_v<P, TrianglePatch>) {
                        params_.triangles.at(p.index) = p.params;
                    } else if constexpr (std::is_same_v<P, HingePatch>) {
                        params_.hinges.at(p.index) = p.params;
                    } else {
                        params_.vertices.at(p.index) = p.params;
                    }
                },
                patch);
        }
    }

    void updateConstraints(const ConstraintSet& constraints) override {
        const std::size_t n = x_.size();
        if (!constraints.frozen.empty() && constraints.frozen.size() != n) {
            throw std::invalid_argument("sim: frozen flags do not match the mesh");
        }
        constraints_ = constraints;
        frozen_.assign(n, 0);
        if (!constraints.frozen.empty()) {
            frozen_ = constraints.frozen;
        }
        closed_.assign(constraints_.sewing.size(), 0);
        latch_closed();
        rebuild_topology();
    }

    void setColliders(const ColliderSet& colliders) override {
        colliders_ = colliders;
        set_colliders_local();
    }

    void step(float dt, const StepSettings& settings) override {
        const auto start = std::chrono::steady_clock::now();
        const int substeps = std::max(1, settings.substeps);
        const double h = dt / static_cast<double>(substeps);
        const V g = to_v(settings.gravity);
        const double keep = 1.0 / (1.0 + settings.global_damping * h);
        contact_stiffness_ = settings.contact_stiffness;
        friction_eps_ =
            std::max(static_cast<double>(settings.friction_speed), min_friction_speed) * h;
        const std::size_t n = x_.size();
        const std::size_t colours = colour_offset_.size() - 1;
        const double air = settings.air_damping;
        Workers& w = *workers_;
        w.run([&](unsigned t) {
            const unsigned count = w.count();
            const auto [v0, v1] = chunk(n, t, count);
            const auto [d0, d1] = chunk(mesh_.triangles.size(), t, count);
            for (int sub = 0; sub < substeps; ++sub) {
                for (std::size_t i = v0; i < v1; ++i) {
                    x_prev_[i] = x_[i];
                    if (frozen_[i] == 0) {
                        y_[i] = x_[i] + h * v_[i] + (h * h) * g;
                        x_[i] = x_[i] + h * v_[i];
                    } else {
                        y_[i] = x_[i];
                    }
                    km1_[i] = x_[i];
                }
                w.sync();
                // Each triangle's air drag, from the start of the substep
                // (detail::drag_coefficient).
                for (std::size_t k = d0; k < d1; ++k) {
                    const auto& tri = mesh_.triangles[k];
                    V normal;
                    drag_[k] = detail::drag_coefficient(
                        params_.triangles[k], air,
                        {x_prev_[tri[0]], x_prev_[tri[1]], x_prev_[tri[2]]},
                        {v_[tri[0]], v_[tri[1]], v_[tri[2]]}, normal);
                    drag_normal_[k] = normal;
                }
                for (std::uint32_t b = 0; b < bodies_.size(); ++b) {
                    choose_start(b, h, t, count);
                }
                w.sync();
                double omega = 1.0;
                bool accelerate = settings.chebyshev_rho > 0.0;
                double last_change = 0.0;
                for (int it = 0; it < settings.iterations; ++it) {
                    for (std::size_t i = v0; i < v1; ++i) {
                        lag_contact(i);
                    }
                    w.sync();
                    for (std::uint32_t b = 0; b < bodies_.size(); ++b) {
                        body_step(b, h, t, count);
                    }
                    w.sync();
                    for (std::size_t c = 0; c < colours; ++c) {
                        const auto [c0, c1] =
                            chunk(colour_offset_[c + 1] - colour_offset_[c], t, count);
                        for (std::size_t k = colour_offset_[c] + c0; k < colour_offset_[c] + c1;
                             ++k) {
                            solve_node(colour_nodes_[k], h);
                        }
                        w.sync();
                    }
                    if (accelerate) {
                        // Chebyshev stops for the rest of the step once the largest move of an
                        // iteration grows: past that it was diverging (a 20 mm satin mesh at rho
                        // 0.95, cloth pinned tighter than its own size). The largest move does not
                        // depend on the thread count, so neither does the decision.
                        double change = 0.0;
                        for (std::size_t i = v0; i < v1; ++i) {
                            change = std::max(change, detail::length(x_[i] - km1_[i]));
                        }
                        largest_change_[t] = change;
                        w.sync();
                        change = *std::max_element(largest_change_.begin(),
                                                   largest_change_.begin() + count);
                        accelerate = it == 0 || change <= last_change;
                        last_change = change;
                    }
                    if (accelerate) {
                        omega = chebyshev_omega(it + 1, settings.chebyshev_rho, omega);
                        for (std::size_t i = v0; i < v1; ++i) {
                            if (frozen_[i] != 0) {
                                continue;
                            }
                            const V accelerated =
                                it == 0 ? x_[i] : omega * (x_[i] - km2_[i]) + km2_[i];
                            km2_[i] = km1_[i];
                            km1_[i] = accelerated;
                            x_[i] = accelerated;
                        }
                        w.sync();
                    }
                }
                for (std::size_t i = v0; i < v1; ++i) {
                    v_[i] = frozen_[i] != 0 ? V{} : (keep / h) * (x_[i] - x_prev_[i]);
                }
                w.sync();
                if (t == 0) {
                    latch_closed();
                }
                w.sync();
            }
        });
        simulated_ += dt;
        max_speed_ = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            max_speed_ = std::max(max_speed_, detail::length(v_[i]));
        }
        last_step_ms_ =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                .count();
    }

    void readPositions(std::span<Vec3f> out) override {
        check_size(out.size());
        for (std::size_t i = 0; i < x_.size(); ++i) {
            out[i] = {static_cast<float>(mesh_.origin.x + x_[i].x),
                      static_cast<float>(mesh_.origin.y + x_[i].y),
                      static_cast<float>(mesh_.origin.z + x_[i].z)};
        }
    }

    void writePositions(std::span<const Vec3f> positions) override {
        check_size(positions.size());
        for (std::size_t i = 0; i < x_.size(); ++i) {
            x_[i] = {positions[i].x - mesh_.origin.x, positions[i].y - mesh_.origin.y,
                     positions[i].z - mesh_.origin.z};
        }
    }

    [[nodiscard]] SolverStats stats() const override {
        SolverStats s;
        s.vertices = static_cast<std::uint32_t>(x_.size());
        s.colours =
            static_cast<std::uint32_t>(colour_offset_.empty() ? 0 : colour_offset_.size() - 1);
        s.threads = workers_ ? workers_->count() : 0;
        s.last_step_ms = last_step_ms_;
        s.max_speed_m_s = static_cast<float>(max_speed_);
        s.simulated_s = simulated_;
        return s;
    }

private:
    static double chebyshev_omega(int k, double rho, double previous) {
        if (k == 1) {
            return 1.0;
        }
        if (k == 2) {
            return 2.0 / (2.0 - rho * rho);
        }
        return 4.0 / (4.0 - rho * rho * previous);
    }

    void check_size(std::size_t size) const {
        if (size != x_.size()) {
            throw std::invalid_argument("sim: position count does not match the mesh");
        }
    }

    void set_colliders_local() {
        if (colliders_.body && !detail::valid(*colliders_.body)) {
            throw std::invalid_argument("sim: the body's distance grid is malformed");
        }
        const V origin{mesh_.origin.x, mesh_.origin.y, mesh_.origin.z};
        planes_.clear();
        for (const Plane& p : colliders_.planes) {
            planes_.push_back({to_v(p.normal), p.offset - detail::dot(to_v(p.normal), origin)});
        }
        spheres_.clear();
        for (const Sphere& sp : colliders_.spheres) {
            spheres_.push_back({V{sp.centre.x, sp.centre.y, sp.centre.z} - origin, sp.radius});
        }
        if (colliders_.body) {
            const Vec3d& o = colliders_.body->origin;
            grid_origin_ = V{o.x, o.y, o.z} - origin;
        }
    }

    // Calls f(phi, g) for each collider closer to x than `thickness`: its signed distance at x
    // and the gradient of that distance.
    template <typename F>
    void for_each_contact(V x, double thickness, F&& f) const {
        for (const LocalPlane& p : planes_) {
            const double phi = detail::dot(p.normal, x) - p.offset;
            if (phi < thickness) {
                f(phi, p.normal);
            }
        }
        for (const LocalSphere& sp : spheres_) {
            const V r = x - sp.centre;
            const double len = detail::length(r);
            if (len > 0.0 && len - sp.radius < thickness) {
                f(len - sp.radius, (1.0 / len) * r);
            }
        }
        if (colliders_.body) {
            const detail::GridSample g = detail::sample(*colliders_.body, x - grid_origin_);
            if (g.phi < thickness) {
                f(g.phi, g.gradient);
            }
        }
    }

    // The friction of vertex i for this iteration (lagged, ADR 0004): mu times the normal force
    // of its strongest contact, k_c (t - phi) |g|, and that contact's unit normal.
    void lag_contact(std::size_t i) {
        double strongest = 0.0;
        V normal{};
        const VertexParams& vp = params_.vertices[i];
        if (frozen_[i] == 0 && vp.friction > 0.0F) {
            const double t = vp.thickness;
            for_each_contact(x_[i], t, [&](double phi, V g) {
                const double len = detail::length(g);
                const double force = contact_stiffness_ * (t - phi) * len;
                if (len > 0.0 && force > strongest) {
                    strongest = force;
                    normal = (1.0 / len) * g;
                }
            });
        }
        mu_lambda_[i] = static_cast<double>(vp.friction) * strongest;
        friction_normal_[i] = normal;
    }

    // Vertex i's contact and friction energy.
    [[nodiscard]] double contact_energy(std::uint32_t i) const {
        const double t = params_.vertices[i].thickness;
        double e = 0.0;
        for_each_contact(x_[i], t, [&](double phi, V) {
            e += detail::contact_energy(phi, t, contact_stiffness_);
        });
        return e + detail::friction_energy(mu_lambda_[i], friction_normal_[i], x_[i] - x_prev_[i],
                                           friction_eps_);
    }

    // A welded pair that has come within closed_distance_m stays closed.
    void latch_closed() {
        for (std::size_t p = 0; p < constraints_.sewing.size(); ++p) {
            const SewingPair& s = constraints_.sewing[p];
            if (s.welded && closed_[p] == 0 &&
                detail::length(x_[s.a] - x_[s.b]) < closed_distance_m) {
                closed_[p] = 1;
            }
        }
    }

    void rebuild_topology() {
        const std::size_t n = x_.size();

        // Pins and tacks as springs over their vertices, coefficients merged per vertex.
        springs_.clear();
        terms_.clear();
        const auto add_terms = [&](const BaryPoint& p, double sign) {
            const auto& t = mesh_.triangles.at(p.triangle);
            for (std::size_t j = 0; j < 3; ++j) {
                const auto first = terms_.begin() + springs_.back().first;
                const auto found = std::find_if(
                    first, terms_.end(), [&](const Term& term) { return term.vertex == t[j]; });
                if (found != terms_.end()) {
                    found->coefficient += sign * p.weights[j];
                } else {
                    terms_.push_back({t[j], sign * p.weights[j]});
                }
            }
            springs_.back().count =
                static_cast<std::uint32_t>(terms_.size()) - springs_.back().first;
        };
        for (const Pin& pin : constraints_.pins) {
            springs_.push_back({static_cast<std::uint32_t>(terms_.size()),
                                0,
                                constraints_.pin_stiffness,
                                {pin.target.x - mesh_.origin.x, pin.target.y - mesh_.origin.y,
                                 pin.target.z - mesh_.origin.z}});
            add_terms(pin.at, 1.0);
        }
        for (const Tack& tack : constraints_.tacks) {
            springs_.push_back(
                {static_cast<std::uint32_t>(terms_.size()), 0, constraints_.tack_stiffness, V{}});
            add_terms(tack.a, 1.0);
            add_terms(tack.b, -1.0);
        }

        // Incidence lists.
        std::vector<std::vector<Incidence>> lists(n);
        for (std::uint32_t t = 0; t < mesh_.triangles.size(); ++t) {
            for (std::uint32_t l = 0; l < 3; ++l) {
                lists.at(mesh_.triangles[t][l]).push_back({t, l, Kind::triangle});
            }
        }
        for (std::uint32_t h = 0; h < mesh_.hinges.size(); ++h) {
            for (std::uint32_t l = 0; l < 4; ++l) {
                lists.at(mesh_.hinges[h].v[l]).push_back({h, l, Kind::hinge});
            }
        }
        for (std::uint32_t p = 0; p < constraints_.sewing.size(); ++p) {
            lists.at(constraints_.sewing[p].a).push_back({p, 0, Kind::sewing});
            lists.at(constraints_.sewing[p].b).push_back({p, 1, Kind::sewing});
        }
        for (std::uint32_t s = 0; s < springs_.size(); ++s) {
            for (std::uint32_t l = 0; l < springs_[s].count; ++l) {
                lists.at(terms_[springs_[s].first + l].vertex).push_back({s, l, Kind::spring});
            }
        }
        incidence_offset_.assign(1, 0);
        incidence_.clear();
        for (const auto& list : lists) {
            incidence_.insert(incidence_.end(), list.begin(), list.end());
            incidence_offset_.push_back(static_cast<std::uint32_t>(incidence_.size()));
        }

        // Nodes: the connected sets of sewn vertices, numbered by their first vertex.
        std::vector<std::uint32_t> parent(n);
        std::iota(parent.begin(), parent.end(), 0U);
        const auto root = [&](std::uint32_t v) {
            while (parent[v] != v) {
                parent[v] = parent[parent[v]];
                v = parent[v];
            }
            return v;
        };
        for (const SewingPair& p : constraints_.sewing) {
            const std::uint32_t a = root(p.a);
            const std::uint32_t b = root(p.b);
            parent[std::max(a, b)] = std::min(a, b);
        }
        node_of_.assign(n, no_index);
        std::vector<std::vector<std::uint32_t>> members;
        for (std::uint32_t v = 0; v < n; ++v) {
            const std::uint32_t r = root(v);
            if (node_of_[r] == no_index) {
                node_of_[r] = static_cast<std::uint32_t>(members.size());
                members.emplace_back();
            }
            node_of_[v] = node_of_[r];
            members[node_of_[v]].push_back(v);
        }
        node_offset_.assign(1, 0);
        node_vertices_.clear();
        for (const auto& m : members) {
            node_vertices_.insert(node_vertices_.end(), m.begin(), m.end());
            node_offset_.push_back(static_cast<std::uint32_t>(node_vertices_.size()));
        }

        // Greedy colouring of the nodes: two nodes sharing an element differ.
        const std::size_t nodes = members.size();
        std::vector<std::uint32_t> colour(nodes, no_index);
        std::vector<std::uint32_t> used; // used[c] == node: colour c is taken by a neighbour
        std::uint32_t colours = 0;
        const auto mark = [&](std::uint32_t node, std::uint32_t vertex) {
            const std::uint32_t c = colour[node_of_[vertex]];
            if (node_of_[vertex] != node && c != no_index) {
                used[c] = node;
            }
        };
        for (std::uint32_t node = 0; node < nodes; ++node) {
            used.assign(colours + 1, no_index);
            for (const std::uint32_t v : members[node]) {
                for (std::uint32_t k = incidence_offset_[v]; k < incidence_offset_[v + 1]; ++k) {
                    const Incidence& inc = incidence_[k];
                    switch (inc.kind) {
                    case Kind::triangle:
                        for (const std::uint32_t u : mesh_.triangles[inc.element]) {
                            mark(node, u);
                        }
                        break;
                    case Kind::hinge:
                        for (const std::uint32_t u : mesh_.hinges[inc.element].v) {
                            mark(node, u);
                        }
                        break;
                    case Kind::sewing:
                        break; // inside the node
                    case Kind::spring:
                        for (std::uint32_t l = 0; l < springs_[inc.element].count; ++l) {
                            mark(node, terms_[springs_[inc.element].first + l].vertex);
                        }
                        break;
                    }
                }
            }
            std::uint32_t c = 0;
            while (used[c] == node) {
                ++c;
            }
            colour[node] = c;
            colours = std::max(colours, c + 1);
        }
        colour_offset_.assign(colours + 1, 0);
        for (std::uint32_t node = 0; node < nodes; ++node) {
            ++colour_offset_[colour[node] + 1];
        }
        std::partial_sum(colour_offset_.begin(), colour_offset_.end(), colour_offset_.begin());
        colour_nodes_.assign(nodes, 0);
        std::vector<std::uint32_t> fill(colour_offset_.begin(), colour_offset_.end() - 1);
        for (std::uint32_t node = 0; node < nodes; ++node) {
            colour_nodes_[fill[colour[node]]++] = node;
        }

        // Bodies: the connected sets of cloth (triangles and sewing). Each moves rigidly in a body
        // step unless it holds a frozen vertex.
        std::iota(parent.begin(), parent.end(), 0U);
        const auto join = [&](std::uint32_t a, std::uint32_t b) {
            a = root(a);
            b = root(b);
            parent[std::max(a, b)] = std::min(a, b);
        };
        for (const auto& t : mesh_.triangles) {
            join(t[0], t[1]);
            join(t[0], t[2]);
        }
        for (const SewingPair& p : constraints_.sewing) {
            join(p.a, p.b);
        }
        std::vector<std::uint32_t> body_of(n, no_index);
        std::vector<std::vector<std::uint32_t>> body_members;
        for (std::uint32_t v = 0; v < n; ++v) {
            const std::uint32_t r = root(v);
            if (body_of[r] == no_index) {
                body_of[r] = static_cast<std::uint32_t>(body_members.size());
                body_members.emplace_back();
            }
            body_of[v] = body_of[r];
            body_members[body_of[v]].push_back(v);
        }
        bodies_.clear();
        body_vertices_.clear();
        body_elements_.clear();
        for (const auto& m : body_members) {
            Body b;
            b.first_vertex = static_cast<std::uint32_t>(body_vertices_.size());
            b.movable =
                std::none_of(m.begin(), m.end(), [&](std::uint32_t v) { return frozen_[v] != 0; });
            body_vertices_.insert(body_vertices_.end(), m.begin(), m.end());
            b.last_vertex = static_cast<std::uint32_t>(body_vertices_.size());
            bodies_.push_back(b);
        }
        // Every element once, under the body of its first vertex; a spring under each body it
        // touches.
        std::vector<std::vector<Incidence>> owned(bodies_.size());
        for (std::uint32_t t = 0; t < mesh_.triangles.size(); ++t) {
            owned[body_of[mesh_.triangles[t][0]]].push_back({t, 0, Kind::triangle});
        }
        for (std::uint32_t h = 0; h < mesh_.hinges.size(); ++h) {
            owned[body_of[mesh_.hinges[h].v[0]]].push_back({h, 0, Kind::hinge});
        }
        for (std::uint32_t p = 0; p < constraints_.sewing.size(); ++p) {
            owned[body_of[constraints_.sewing[p].a]].push_back({p, 0, Kind::sewing});
        }
        for (std::uint32_t sp = 0; sp < springs_.size(); ++sp) {
            for (std::size_t b = 0; b < bodies_.size(); ++b) {
                for (std::uint32_t l = 0; l < springs_[sp].count; ++l) {
                    if (body_of[terms_[springs_[sp].first + l].vertex] == b) {
                        owned[b].push_back({sp, 0, Kind::spring});
                        break;
                    }
                }
            }
        }
        body_springs_.clear();
        for (std::size_t b = 0; b < bodies_.size(); ++b) {
            bodies_[b].first_element = static_cast<std::uint32_t>(body_elements_.size());
            body_elements_.insert(body_elements_.end(), owned[b].begin(), owned[b].end());
            bodies_[b].last_element = static_cast<std::uint32_t>(body_elements_.size());
            bodies_[b].first_spring = static_cast<std::uint32_t>(body_springs_.size());
            for (const Incidence& inc : owned[b]) {
                if (inc.kind == Kind::spring) {
                    body_springs_.push_back(inc.element);
                }
            }
            bodies_[b].last_spring = static_cast<std::uint32_t>(body_springs_.size());
        }
        body_of_ = std::move(body_of);
        std::size_t most_vertices = 0;
        std::size_t most_elements = 0;
        for (const Body& b : bodies_) {
            most_vertices = std::max<std::size_t>(most_vertices, b.last_vertex - b.first_vertex);
            most_elements = std::max<std::size_t>(most_elements, b.last_element - b.first_element);
        }
        body_start_.assign(most_vertices, V{});
        rigid_.assign(bodies_.size(), RigidMotion{});
        vertex_terms_.assign(most_vertices, 0.0);
        element_terms_.assign(most_elements, 0.0);
    }

    [[nodiscard]] double hinge_scale(const Hinge& h) const {
        for (const std::uint32_t p : h.seam_pairs) {
            if (p != no_index && closed_[p] == 0) {
                return 0.0;
            }
        }
        return 1.0;
    }

    // The displacement of each of an element's vertices in this step.
    template <std::size_t N>
    [[nodiscard]] std::array<V, N> displacement(const std::array<std::uint32_t, N>& v) const {
        std::array<V, N> d;
        for (std::size_t j = 0; j < N; ++j) {
            d[j] = x_[v[j]] - x_prev_[v[j]];
        }
        return d;
    }

    // Adds every element's gradient and Hessian block at vertex i, the elastic part to `out` and
    // the damping and air drag to `damping`; sewing springs only when asked.
    void accumulate(std::uint32_t i, bool with_sewing, double h, B& out, B& damping) const {
        const V dx = x_[i] - x_prev_[i];
        for (std::uint32_t k = incidence_offset_[i]; k < incidence_offset_[i + 1]; ++k) {
            const Incidence& inc = incidence_[k];
            switch (inc.kind) {
            case Kind::triangle: {
                const auto& t = mesh_.triangles[inc.element];
                const TriangleParams& tp = params_.triangles[inc.element];
                const std::array<V, 3> x{x_[t[0]], x_[t[1]], x_[t[2]]};
                const std::array<V, 3> d = displacement(t);
                detail::membrane_block(tp, x, inc.local, out, &d, tp.damping / h, &damping);
                detail::strain_limit_block(tp, x, inc.local, out);
                const double c = drag_[inc.element];
                const V normal = drag_normal_[inc.element];
                if (c > 0.0) {
                    damping.gradient =
                        damping.gradient + ((c / h) * detail::dot(normal, dx)) * normal;
                    detail::add_outer(damping.hessian, c / h, normal);
                }
                break;
            }
            case Kind::hinge: {
                const Hinge& hg = mesh_.hinges[inc.element];
                const double scale = hinge_scale(hg);
                if (scale == 0.0) {
                    break;
                }
                const HingeParams& hp = params_.hinges[inc.element];
                const std::array<V, 4> x{x_[hg.v[0]], x_[hg.v[1]], x_[hg.v[2]], x_[hg.v[3]]};
                const std::array<V, 4> d = displacement(hg.v);
                detail::hinge_block(hp, x, inc.local, scale, out, &d, hp.damping / h, &damping);
                break;
            }
            case Kind::sewing: {
                if (!with_sewing) {
                    break;
                }
                const SewingPair& p = constraints_.sewing[inc.element];
                const double stiffness = closed_[inc.element] != 0 ? constraints_.closed_stiffness
                                                                   : constraints_.sewing_stiffness;
                detail::spring_block(stiffness, inc.local == 0 ? 1.0 : -1.0, x_[p.a] - x_[p.b],
                                     out);
                break;
            }
            case Kind::spring: {
                const PointSpring& s = springs_[inc.element];
                V residual = V{} - s.target;
                for (std::uint32_t l = 0; l < s.count; ++l) {
                    const Term& term = terms_[s.first + l];
                    residual = residual + term.coefficient * x_[term.vertex];
                }
                detail::spring_block(s.stiffness, terms_[s.first + inc.local].coefficient, residual,
                                     out);
                break;
            }
            }
        }
        const double thickness = params_.vertices[i].thickness;
        for_each_contact(x_[i], thickness, [&](double phi, V g) {
            detail::contact_block(phi, g, thickness, contact_stiffness_, out);
        });
        detail::friction_block(mu_lambda_[i], friction_normal_[i], dx, friction_eps_, out);
    }

    // The vertex's own inertia term of the incremental potential.
    [[nodiscard]] B inertia(std::uint32_t i, double h) const {
        const double m = params_.vertices[i].mass / (h * h);
        B b;
        b.gradient = m * (x_[i] - y_[i]);
        detail::add_diagonal(b.hessian, m);
        return b;
    }

    // The part of the incremental potential that vertex i takes part in, without damping: its
    // inertia and the energy of every element it belongs to; sewing springs only when asked.
    [[nodiscard]] double energy(std::uint32_t i, bool with_sewing, double h) const {
        const V r = x_[i] - y_[i];
        double e = 0.5 * (params_.vertices[i].mass / (h * h)) * detail::dot(r, r);
        for (std::uint32_t k = incidence_offset_[i]; k < incidence_offset_[i + 1]; ++k) {
            const Incidence& inc = incidence_[k];
            switch (inc.kind) {
            case Kind::triangle: {
                const auto& t = mesh_.triangles[inc.element];
                const TriangleParams& tp = params_.triangles[inc.element];
                const std::array<V, 3> x{x_[t[0]], x_[t[1]], x_[t[2]]};
                e += detail::membrane_energy(tp, x) + detail::strain_limit_energy(tp, x);
                break;
            }
            case Kind::hinge: {
                const Hinge& hg = mesh_.hinges[inc.element];
                const std::array<V, 4> x{x_[hg.v[0]], x_[hg.v[1]], x_[hg.v[2]], x_[hg.v[3]]};
                e += hinge_scale(hg) * detail::hinge_energy(params_.hinges[inc.element], x);
                break;
            }
            case Kind::sewing: {
                if (with_sewing) {
                    const SewingPair& p = constraints_.sewing[inc.element];
                    e += detail::spring_energy(
                        closed_[inc.element] != 0
                            ? static_cast<double>(constraints_.closed_stiffness)
                            : static_cast<double>(constraints_.sewing_stiffness),
                        x_[p.a] - x_[p.b]);
                }
                break;
            }
            case Kind::spring: {
                const PointSpring& s = springs_[inc.element];
                V residual = V{} - s.target;
                for (std::uint32_t l = 0; l < s.count; ++l) {
                    const Term& term = terms_[s.first + l];
                    residual = residual + term.coefficient * x_[term.vertex];
                }
                e += detail::spring_energy(s.stiffness, residual);
                break;
            }
            }
        }
        return e + contact_energy(i);
    }

    // Moves node_vertices_[first, last) by alpha d, for the largest alpha of 1, 1/2, ..., 1/128
    // that does not raise their energy plus the quadratic model of the damping (by d itself when it
    // is shorter than whole_step_m). A full Newton step
    // on the nonconvex cloth energy (a hinge folded far from rest, a yarn in compression) can
    // overshoot without bound; without this backtracking, drapes and pinned sheets diverged.
    void descend(std::uint32_t first, std::uint32_t last, bool with_sewing, double h, V d,
                 const B& damping) {
        if (detail::dot(d, d) < whole_step_m * whole_step_m) {
            for (std::uint32_t k = first; k < last; ++k) {
                x_[node_vertices_[k]] = x_[node_vertices_[k]] + d;
            }
            return;
        }
        thread_local std::vector<V> start;
        start.clear();
        double before = 0.0;
        for (std::uint32_t k = first; k < last; ++k) {
            start.push_back(x_[node_vertices_[k]]);
            before += energy(node_vertices_[k], with_sewing, h);
        }
        double alpha = 1.0;
        for (int attempt = 0; attempt < 8; ++attempt, alpha *= 0.5) {
            const V s = alpha * d;
            double after = detail::dot(damping.gradient, s) +
                           0.5 * detail::dot(s, detail::mul(damping.hessian, s));
            for (std::uint32_t k = first; k < last; ++k) {
                x_[node_vertices_[k]] = start[k - first] + s;
            }
            for (std::uint32_t k = first; k < last; ++k) {
                after += energy(node_vertices_[k], with_sewing, h);
            }
            if (after <= before) {
                return;
            }
        }
        for (std::uint32_t k = first; k < last; ++k) {
            x_[node_vertices_[k]] = start[k - first];
        }
    }

    // Vertex i's share of a body's incremental potential: its inertia, contact and friction.
    [[nodiscard]] double vertex_energy(std::uint32_t i, double h) const {
        const V r = x_[i] - y_[i];
        return 0.5 * (params_.vertices[i].mass / (h * h)) * detail::dot(r, r) + contact_energy(i);
    }

    // The energy of one element a body carries; sewing springs always count.
    [[nodiscard]] double element_energy(const Incidence& inc) const {
        switch (inc.kind) {
        case Kind::triangle: {
            const auto& t = mesh_.triangles[inc.element];
            const TriangleParams& tp = params_.triangles[inc.element];
            const std::array<V, 3> x{x_[t[0]], x_[t[1]], x_[t[2]]};
            return detail::membrane_energy(tp, x) + detail::strain_limit_energy(tp, x);
        }
        case Kind::hinge: {
            const Hinge& hg = mesh_.hinges[inc.element];
            const std::array<V, 4> x{x_[hg.v[0]], x_[hg.v[1]], x_[hg.v[2]], x_[hg.v[3]]};
            return hinge_scale(hg) * detail::hinge_energy(params_.hinges[inc.element], x);
        }
        case Kind::sewing: {
            const SewingPair& p = constraints_.sewing[inc.element];
            return detail::spring_energy(closed_[inc.element] != 0
                                             ? static_cast<double>(constraints_.closed_stiffness)
                                             : static_cast<double>(constraints_.sewing_stiffness),
                                         x_[p.a] - x_[p.b]);
        }
        case Kind::spring:
            return detail::spring_energy(springs_[inc.element].stiffness,
                                         spring_residual(springs_[inc.element]));
        }
        return 0.0;
    }

    // The incremental potential of one body, without damping: its vertices' inertia, contact and
    // friction, and every element it carries. Every worker calls it together: each evaluates its
    // share of the terms, and worker 0 adds them up in body order, as one thread would, so the sum
    // does not depend on the thread count. Every worker gets the sum.
    [[nodiscard]] double body_energy(const Body& b, double h, unsigned t, unsigned count) {
        const auto [v0, v1] = chunk(b.last_vertex - b.first_vertex, t, count);
        for (std::size_t k = v0; k < v1; ++k) {
            vertex_terms_[k] = vertex_energy(body_vertices_[b.first_vertex + k], h);
        }
        const auto [e0, e1] = chunk(b.last_element - b.first_element, t, count);
        for (std::size_t k = e0; k < e1; ++k) {
            element_terms_[k] = element_energy(body_elements_[b.first_element + k]);
        }
        workers_->sync();
        if (t == 0) {
            double e = 0.0;
            for (std::uint32_t k = 0; k < b.last_vertex - b.first_vertex; ++k) {
                e += vertex_terms_[k];
            }
            for (std::uint32_t k = 0; k < b.last_element - b.first_element; ++k) {
                e += element_terms_[k];
            }
            body_energy_ = e;
        }
        workers_->sync();
        return body_energy_;
    }

    // Starts a body at x + alpha h v for the first alpha of 1, 1/2 and 1/4 whose incremental
    // potential is no higher than at x itself, else at x. Gauss-Seidel stops short of the minimum
    // on stiff cloth, and from x + h v the part it leaves becomes velocity: cloth pinned 40 mm
    // short of its width and tacked at the far corner was driven against its strain limit every
    // substep and flailed at 3 to 5 m/s. Moving freely (falling, swinging), x + h v is the lower
    // and is kept.
    // Every worker calls it together, as body_energy.
    void choose_start(std::uint32_t index, double h, unsigned t, unsigned count) {
        const Body& b = bodies_[index];
        const auto [v0, v1] = chunk(b.last_vertex - b.first_vertex, t, count);
        const auto place = [&](double alpha) {
            for (std::size_t k = b.first_vertex + v0; k < b.first_vertex + v1; ++k) {
                const std::uint32_t i = body_vertices_[k];
                if (frozen_[i] == 0) {
                    x_[i] = x_prev_[i] + (alpha * h) * v_[i];
                    km1_[i] = x_[i];
                }
            }
            workers_->sync();
        };
        const double full = body_energy(b, h, t, count);
        place(0.0);
        const double still = body_energy(b, h, t, count);
        double alpha = 1.0;
        for (int attempt = 0; attempt < 3; ++attempt, alpha *= 0.5) {
            place(alpha);
            if ((attempt == 0 ? full : body_energy(b, h, t, count)) <= still) {
                return;
            }
        }
        place(0.0);
    }

    [[nodiscard]] V spring_residual(const PointSpring& s) const {
        V residual = V{} - s.target;
        for (std::uint32_t l = 0; l < s.count; ++l) {
            const Term& term = terms_[s.first + l];
            residual = residual + term.coefficient * x_[term.vertex];
        }
        return residual;
    }

    // Moves a whole body by the rigid motion (translation t, small rotation w about its centre of
    // mass c: dx_i = t + w x (x_i - c)) that minimises the incremental potential, with a
    // backtracking line search. Gauss-Seidel corrects a vertex against its neighbours, and a
    // membrane is thousands of times stiffer than a vertex's inertia over a step, so vertex by
    // vertex a sheet barely translates or turns in its own plane: a falling upright sheet fell
    // 2 mm in 0.5 s, a pinned one swung at 2 cm/s. Elastic energy does not change under rigid
    // motion, so only inertia, contact, friction and the pins and tacks enter this 6 x 6 solve.
    //
    // Every worker calls it together, as rigid_motion and body_energy.
    void body_step(std::uint32_t index, double h, unsigned t, unsigned count) {
        const Body& b = bodies_[index];
        if (!b.movable) {
            return;
        }
        if (!rigid_motion(index, h, t, count)) {
            return;
        }
        const RigidMotion& motion = rigid_[index];
        const auto [v0, v1] = chunk(b.last_vertex - b.first_vertex, t, count);
        for (std::size_t k = v0; k < v1; ++k) {
            body_start_[k] = x_[body_vertices_[b.first_vertex + k]];
        }
        const double before = body_energy(b, h, t, count);
        double alpha = 1.0;
        for (int attempt = 0; attempt < 8; ++attempt, alpha *= 0.5) {
            for (std::size_t k = v0; k < v1; ++k) {
                const V start = body_start_[k];
                const V q = start - motion.centre;
                const V move = alpha * (motion.translation + detail::cross(motion.rotation, q));
                x_[body_vertices_[b.first_vertex + k]] = start + move;
            }
            workers_->sync();
            if (body_energy(b, h, t, count) <= before) {
                return;
            }
        }
        for (std::size_t k = v0; k < v1; ++k) {
            x_[body_vertices_[b.first_vertex + k]] = body_start_[k];
        }
        workers_->sync();
    }

    // The rigid motion of body_step, into rigid_[index]: the Newton step on the 6 x 6 system of
    // the body's inertia, contact, friction, pins and tacks; not found when the body has no mass or
    // the system is singular. Every worker calls it together. The mass and the three components of
    // its centre are four separate sums, and each row of the system is a separate sum over the same
    // terms in the same order, so the workers share them out whole: each sum is added up as one
    // thread would, and the result does not depend on the thread count.
    bool rigid_motion(std::uint32_t index, double h, unsigned t, unsigned count) {
        const Body& b = bodies_[index];
        const auto [s0, s1] = chunk(4, t, count);
        for (std::size_t j = s0; j < s1; ++j) {
            double sum = 0.0;
            for (std::uint32_t k = b.first_vertex; k < b.last_vertex; ++k) {
                const std::uint32_t i = body_vertices_[k];
                const double m = params_.vertices[i].mass;
                sum = j == 0 ? sum + m : sum + m * (j == 1 ? x_[i].x : j == 2 ? x_[i].y : x_[i].z);
            }
            mass_centre_[j] = sum;
        }
        workers_->sync();
        const double mass = mass_centre_[0];
        if (!(mass > 0.0)) {
            return false;
        }
        const V c = (1.0 / mass) * V{mass_centre_[1], mass_centre_[2], mass_centre_[3]};
        const auto [r0, r1] = chunk(6, t, count);
        for (std::size_t r = r0; r < r1; ++r) {
            rigid_row(b, index, h, c, r);
        }
        workers_->sync();
        if (t == 0) {
            std::array<double, 6> d{};
            rigid_[index] =
                solve6(rigid_a_, rigid_g_, d)
                    ? RigidMotion{V{-d[0], -d[1], -d[2]}, V{-d[3], -d[4], -d[5]}, c, true}
                    : RigidMotion{};
        }
        workers_->sync();
        return rigid_[index].found;
    }

    // Row r of rigid_motion's gradient g (6) and Hessian A (6 x 6) in (t, w), into rigid_g_[r] and
    // rigid_a_[r]. A point term with weight s, arm q (dx = s t + w x q), gradient f and Hessian
    // a I + e n n^T adds J^T f and J^T H J.
    void rigid_row(const Body& b, std::uint32_t index, double h, V c, std::size_t r) {
        double g = 0.0;
        std::array<double, 6> a{};
        const auto add = [&](double s, V q, V f, double iso, double nk, V n) {
            if (r < 3) {
                g += s * (r == 0 ? f.x : r == 1 ? f.y : f.z);
            } else {
                const V qf = detail::cross(q, f);
                g += r == 3 ? qf.x : r == 4 ? qf.y : qf.z;
            }
            // Columns of J: for t_k, s e_k; for w_k, e_k x q.
            const std::array<V, 6> col{V{s, 0, 0},
                                       V{0, s, 0},
                                       V{0, 0, s},
                                       detail::cross(V{1, 0, 0}, q),
                                       detail::cross(V{0, 1, 0}, q),
                                       detail::cross(V{0, 0, 1}, q)};
            const V hr = iso * col[r] + (nk * detail::dot(n, col[r])) * n;
            for (std::size_t k = 0; k < 6; ++k) {
                a[k] += detail::dot(hr, col[k]);
            }
        };
        for (std::uint32_t k = b.first_vertex; k < b.last_vertex; ++k) {
            const std::uint32_t i = body_vertices_[k];
            const double m = params_.vertices[i].mass / (h * h);
            const V q = x_[i] - c;
            add(1.0, q, m * (x_[i] - y_[i]), m, 0.0, V{});
            const double thickness = params_.vertices[i].thickness;
            const double kc = contact_stiffness_;
            for_each_contact(x_[i], thickness, [&](double phi, V grad) {
                add(1.0, q, (-kc * (thickness - phi)) * grad, 0.0, kc, grad);
            });
            if (mu_lambda_[i] > 0.0) {
                const V n = friction_normal_[i];
                const V dx = x_[i] - x_prev_[i];
                const double cf = detail::friction_factor(mu_lambda_[i], n, dx, friction_eps_);
                add(1.0, q, cf * detail::tangential(n, dx), cf, -cf, n);
            }
        }
        for (std::uint32_t k = b.first_spring; k < b.last_spring; ++k) {
            const PointSpring& sp = springs_[body_springs_[k]];
            double s = 0.0;
            V q{};
            for (std::uint32_t l = 0; l < sp.count; ++l) {
                const Term& term = terms_[sp.first + l];
                if (body_of_[term.vertex] == index) {
                    s += term.coefficient;
                    q = q + term.coefficient * (x_[term.vertex] - c);
                }
            }
            // A spring is a stiffness k on its residual R: gradient k R, Hessian k I on dR = J dq.
            const double ks = sp.stiffness;
            const V f = ks * spring_residual(sp);
            // J = [s I, -[q]x]: the point helper takes the arm q and the weight s.
            add(s, q, f, ks, 0.0, V{});
        }
        rigid_g_[r] = g;
        rigid_a_[r] = a;
    }

    // Solves a d = g for a symmetric positive definite 6 x 6 matrix by Gaussian elimination with
    // partial pivoting. False when it is singular.
    static bool solve6(std::array<std::array<double, 6>, 6> a, std::array<double, 6> g,
                       std::array<double, 6>& d) {
        double scale = 0.0;
        for (std::size_t r = 0; r < 6; ++r) {
            scale = std::max(scale, std::abs(a[r][r]));
        }
        for (std::size_t col = 0; col < 6; ++col) {
            std::size_t pivot = col;
            for (std::size_t r = col + 1; r < 6; ++r) {
                if (std::abs(a[r][col]) > std::abs(a[pivot][col])) {
                    pivot = r;
                }
            }
            if (!(std::abs(a[pivot][col]) > 1e-12 * scale)) {
                return false;
            }
            std::swap(a[pivot], a[col]);
            std::swap(g[pivot], g[col]);
            for (std::size_t r = col + 1; r < 6; ++r) {
                const double f = a[r][col] / a[col][col];
                for (std::size_t k = col; k < 6; ++k) {
                    a[r][k] -= f * a[col][k];
                }
                g[r] -= f * g[col];
            }
        }
        for (std::size_t r = 6; r-- > 0;) {
            double sum = g[r];
            for (std::size_t k = r + 1; k < 6; ++k) {
                sum -= a[r][k] * d[k];
            }
            d[r] = sum / a[r][r];
        }
        return true;
    }

    void solve_node(std::uint32_t node, double h) {
        const std::uint32_t first = node_offset_[node];
        const std::uint32_t last = node_offset_[node + 1];
        bool any_frozen = false;
        for (std::uint32_t k = first; k < last; ++k) {
            any_frozen = any_frozen || frozen_[node_vertices_[k]] != 0;
        }
        if (last - first > 1 && !any_frozen) {
            B sum;
            B damping;
            for (std::uint32_t k = first; k < last; ++k) {
                const std::uint32_t i = node_vertices_[k];
                B b = inertia(i, h);
                accumulate(i, false, h, b, damping);
                sum.gradient = sum.gradient + b.gradient;
                detail::add_scaled(sum.hessian, 1.0, b.hessian);
            }
            sum.gradient = sum.gradient + damping.gradient;
            detail::add_scaled(sum.hessian, 1.0, damping.hessian);
            V d;
            if (detail::solve(sum.hessian, -1.0 * sum.gradient, d)) {
                descend(first, last, false, h, d, damping);
            }
        }
        for (std::uint32_t k = first; k < last; ++k) {
            const std::uint32_t i = node_vertices_[k];
            if (frozen_[i] != 0) {
                continue;
            }
            B b = inertia(i, h);
            B damping;
            accumulate(i, true, h, b, damping);
            b.gradient = b.gradient + damping.gradient;
            detail::add_scaled(b.hessian, 1.0, damping.hessian);
            V d;
            if (detail::solve(b.hessian, -1.0 * b.gradient, d)) {
                descend(k, k + 1, true, h, d, damping);
            }
        }
    }

    CpuSolverOptions options_;
    std::unique_ptr<Workers> workers_;
    SimMesh mesh_;
    ElementParams params_;
    ConstraintSet constraints_;
    ColliderSet colliders_;
    std::vector<LocalPlane> planes_;
    std::vector<LocalSphere> spheres_;
    V grid_origin_{};                // the body grid's origin, garment-local
    double contact_stiffness_ = 0.0; // k_c of this step, N/m
    double friction_eps_ = 0.0;      // eps_v h of this step, m

    std::vector<std::uint8_t> frozen_;
    std::vector<std::uint8_t> closed_; // per sewing pair
    std::vector<PointSpring> springs_;
    std::vector<Term> terms_;
    std::vector<std::uint32_t> incidence_offset_;
    std::vector<Incidence> incidence_;
    std::vector<std::uint32_t> node_of_;
    std::vector<std::uint32_t> node_offset_;
    std::vector<std::uint32_t> node_vertices_;
    std::vector<std::uint32_t> colour_offset_{0};
    std::vector<std::uint32_t> colour_nodes_;

    std::vector<V> x_, v_, x_prev_, y_, km1_, km2_;
    std::vector<double> mu_lambda_;  // per vertex, mu times the lagged normal force, N
    std::vector<V> friction_normal_; // per vertex, the lagged contact normal
    std::vector<double> drag_;       // per triangle, this substep's drag coefficient c
    std::vector<V> drag_normal_;     // per triangle, the normal it acts along
    std::vector<Body> bodies_;
    std::vector<std::uint32_t> body_vertices_;
    std::vector<Incidence> body_elements_;
    std::vector<std::uint32_t> body_of_;
    std::vector<V> body_start_;         // scratch for the body step's line search
    std::vector<double> vertex_terms_;  // scratch for body_energy, per body vertex
    std::vector<double> element_terms_; // scratch for body_energy, per body element
    double body_energy_ = 0.0;          // body_energy's sum, from worker 0 to all
    std::vector<RigidMotion> rigid_;    // per body, rigid_motion's result from worker 0 to all
    std::vector<std::uint32_t> body_springs_; // the springs each body carries, in element order
    std::array<double, 4> mass_centre_{};     // rigid_motion: mass, and mass times the centre
    std::array<double, 6> rigid_g_{};         // rigid_motion: the gradient
    std::array<std::array<double, 6>, 6> rigid_a_{}; // rigid_motion: the Hessian
    std::vector<double> largest_change_;             // per worker, for the Chebyshev guard
    double simulated_ = 0.0;
    double last_step_ms_ = 0.0;
    double max_speed_ = 0.0;
};

} // namespace

std::unique_ptr<ISolver> make_cpu_solver(const CpuSolverOptions& options) {
    return std::make_unique<CpuSolver>(options);
}

} // namespace fuail::sim
