#include "application.hpp"

#include "embedded_font.hpp"
#include "screenshot.hpp"
#include "shell.hpp"
#include "surface.hpp"
#include "theme.hpp"

#include <fuail/core/machine_config.hpp>
#include <fuail/core/message.hpp>
#include <fuail/core/paths.hpp>
#include <fuail/core/product.hpp>
#include <fuail/render/gpu.hpp>
#include <fuail/render/target.hpp>

#include <GLFW/glfw3.h>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_wgpu.h>
#include <initializer_list>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fuail::app {

namespace {

// Initial window size in screen units at 100%; GLFW scales it to the monitor.
constexpr int window_width = 1280;
constexpr int window_height = 800;
constexpr int smoke_test_frames = 10;

std::string last_glfw_error;

void on_glfw_error(int /*code*/, const char* description) {
    last_glfw_error = description;
}

class GlfwSession {
public:
    GlfwSession() : ok_(glfwInit() == GLFW_TRUE) {}
    ~GlfwSession() {
        if (ok_) {
            glfwTerminate();
        }
    }
    GlfwSession(const GlfwSession&) = delete;
    GlfwSession& operator=(const GlfwSession&) = delete;
    GlfwSession(GlfwSession&&) = delete;
    GlfwSession& operator=(GlfwSession&&) = delete;

    [[nodiscard]] bool ok() const { return ok_; }

private:
    bool ok_;
};

i18n::Language other_language(i18n::Language language) {
    return language == i18n::Language::en ? i18n::Language::ga : i18n::Language::en;
}

class Application {
public:
    Application(i18n::Translator& tr, const Options& options)
        : tr_(tr), options_(options), shell_(tr) {}
    ~Application();
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;
    Application(Application&&) = delete;
    Application& operator=(Application&&) = delete;

    ExitCode run();

private:
    ExitCode start();
    ExitCode loop();
    // Empty on success, otherwise the string-table key of the error to report.
    std::string_view configure_surface(std::uint32_t width, std::uint32_t height);
    void apply_look(); // the settings' theme and scale, on this monitor
    void set_up_shell();
    void render_frame(const wgpu::Texture& texture) const;
    ExitCode save_screenshot(const wgpu::Texture& texture, const std::string& path);
    ExitCode fail(ExitCode code, std::string_view key, std::initializer_list<i18n::Arg> args) const;

    i18n::Translator& tr_;
    const Options& options_;
    // Declaration order is teardown order in reverse: the window outlives the GPU objects that
    // present to it, and GLFW outlives the window.
    GlfwSession glfw_;
    GLFWwindow* window_ = nullptr;
    render::Gpu gpu_;
    wgpu::Surface surface_;
    wgpu::SurfaceConfiguration surface_config_;
    ImGuiContext* imgui_ = nullptr;
    bool imgui_glfw_ = false;
    bool imgui_wgpu_ = false;
    Shell shell_;
    float content_scale_ = 0.0F;
    editor::Theme shown_theme_ = editor::Theme::dark;
    double shown_scale_ = 1.0;
};

Application::~Application() {
    if (imgui_wgpu_) {
        ImGui_ImplWGPU_Shutdown();
    }
    if (imgui_glfw_) {
        ImGui_ImplGlfw_Shutdown();
    }
    if (imgui_ != nullptr) {
        ImGui::DestroyContext(imgui_);
    }
    if (surface_config_.device != nullptr) {
        surface_.Unconfigure();
    }
    surface_ = nullptr;
    if (window_ != nullptr) {
        glfwDestroyWindow(window_);
    }
}

ExitCode Application::fail(ExitCode code, std::string_view key,
                           std::initializer_list<i18n::Arg> args) const {
    // {product} first, so text from outside (such as a driver message) is never re-scanned.
    const std::string text = i18n::substitute(tr_.get(key), {{"product", product::display_name}});
    std::cerr << i18n::substitute(text, args) << '\n';
    return code;
}

ExitCode Application::run() {
    const ExitCode started = start();
    return started == ExitCode::ok ? loop() : started;
}

ExitCode Application::start() {
    if (!glfw_.ok()) {
        return fail(ExitCode::unavailable, "app.error.no_display", {{"detail", last_glfw_error}});
    }
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
    const std::string title(product::display_name);
    window_ = glfwCreateWindow(window_width, window_height, title.c_str(), nullptr, nullptr);
    if (window_ == nullptr) {
        // GLFW started, so there is a display: this is a real failure, not a skip.
        return fail(ExitCode::failed, "app.error.window", {{"detail", last_glfw_error}});
    }
#if defined(_WIN32)
    darken_title_bar(window_);
#endif

    if (gpu_.instance() != nullptr) {
        surface_ = wgpu::Surface::Acquire(create_surface(gpu_.instance().Get(), window_));
    }
    if (surface_ == nullptr) {
        return fail(ExitCode::failed, "app.error.surface", {});
    }
    std::string error;
    render::GpuOptions gpu_options;
    gpu_options.compatible_surface = surface_;
    gpu_options.shader_cache = render::user_shader_cache();
    switch (gpu_.init(gpu_options, error)) {
    case render::GpuStatus::ok:
        break;
    case render::GpuStatus::no_adapter:
        return fail(ExitCode::unavailable, "app.error.no_gpu", {{"detail", error}});
    case render::GpuStatus::failed:
        return fail(ExitCode::failed, "app.error.gpu", {{"detail", error}});
    }
    int width = 0;
    int height = 0;
    glfwGetFramebufferSize(window_, &width, &height);
    if (const std::string_view key = configure_surface(static_cast<std::uint32_t>(width),
                                                       static_cast<std::uint32_t>(height));
        !key.empty()) {
        return fail(ExitCode::failed, key, {});
    }

    IMGUI_CHECKVERSION();
    imgui_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    // ImGui's flag type is a plain int, so the bitwise OR is on signed values by design.
    // NOLINTNEXTLINE(bugprone-signed-bitwise)
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    // The layouts are in the user's settings (FR-APP-02); nothing is written to the working
    // directory.
    io.IniFilename = nullptr;

    ImFontConfig font_config;
    font_config.FontDataOwnedByAtlas = false;
    const std::string_view font = detail::noto_sans_regular();
    // ImGui takes a non-const pointer but only reads font data it does not own.
    if (io.Fonts->AddFontFromMemoryTTF(const_cast<char*>(font.data()),
                                       static_cast<int>(font.size()), 0.0F,
                                       &font_config) == nullptr) {
        return fail(ExitCode::failed, "app.error.font", {});
    }
    content_scale_ = ImGui_ImplGlfw_GetContentScaleForWindow(window_);
    set_up_shell();
    apply_look();

    imgui_glfw_ = ImGui_ImplGlfw_InitForOther(window_, true);
    ImGui_ImplWGPU_InitInfo init_info;
    init_info.Device = gpu_.device().Get();
    init_info.RenderTargetFormat = static_cast<WGPUTextureFormat>(surface_config_.format);
    imgui_wgpu_ = ImGui_ImplWGPU_Init(&init_info);
    if (!imgui_glfw_ || !imgui_wgpu_) {
        return fail(ExitCode::failed, "app.error.ui_start", {});
    }
    if (options_.fabric_library) {
        shell_.set_fabric_library(*options_.fabric_library);
    }
    if (options_.open) {
        if (const std::optional<Message> problem = shell_.open_project(*options_.open)) {
            std::cerr << tr_.format(*problem) << '\n';
            return ExitCode::failed;
        }
    }
    if (options_.play) {
        shell_.play_on_start();
    }
    return ExitCode::ok;
}

void Application::set_up_shell() {
    Message problem;
    const std::optional<std::filesystem::path> machine_file =
        options_.machine_config ? std::optional(to_path(*options_.machine_config))
                                : find_machine_config(program_folder());
    const MachineConfig machine = read_machine_config(machine_file, problem);
    std::filesystem::path folder;
    if (options_.profile) {
        folder = to_path(*options_.profile);
    } else if (!options_.smoke_test && !options_.screenshot) {
        folder = editor::user_folder();
    }
    shell_.set_up(
        {.machine = machine,
         .machine_file = machine_file ? std::optional(path_text(*machine_file)) : std::nullopt,
         .machine_problem = problem,
         .folder = folder,
         .keep_language = options_.language_given});
    if (!problem.empty()) {
        std::cerr << tr_.format(problem) << '\n';
    }
}

std::string_view Application::configure_surface(std::uint32_t width, std::uint32_t height) {
    // The format is chosen even while the window has no area, because ImGui needs it at start.
    if (surface_config_.device == nullptr) {
        wgpu::SurfaceCapabilities capabilities;
        if (surface_.GetCapabilities(gpu_.adapter(), &capabilities) != wgpu::Status::Success) {
            return "app.error.surface";
        }
        // Non-sRGB formats: ImGui's colours are already gamma-encoded.
        const std::span formats(capabilities.formats, capabilities.formatCount);
        for (const wgpu::TextureFormat format : formats) {
            if (format == wgpu::TextureFormat::BGRA8Unorm ||
                format == wgpu::TextureFormat::RGBA8Unorm) {
                surface_config_.format = format;
                break;
            }
        }
        if (surface_config_.format == wgpu::TextureFormat::Undefined) {
            return "app.error.surface";
        }
        surface_config_.usage = wgpu::TextureUsage::RenderAttachment;
        if (options_.screenshot) {
            if ((capabilities.usages & wgpu::TextureUsage::CopySrc) == wgpu::TextureUsage::None) {
                return "app.error.screenshot_unsupported";
            }
            surface_config_.usage |= wgpu::TextureUsage::CopySrc;
        }
        surface_config_.presentMode = wgpu::PresentMode::Fifo;
        surface_config_.device = gpu_.device();
    }
    if (width == 0 || height == 0) {
        return {};
    }
    surface_config_.width = width;
    surface_config_.height = height;
    surface_.Configure(&surface_config_);
    return {};
}

void Application::apply_look() {
    const editor::Settings& settings = shell_.settings();
    shown_theme_ = settings.theme;
    shown_scale_ = options_.ui_scale.value_or(settings.ui_scale);
    apply_style(shown_theme_, shown_scale_, content_scale_);
}

void Application::render_frame(const wgpu::Texture& texture) const {
    const ImVec4 background = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
    wgpu::RenderPassColorAttachment attachment;
    attachment.view = texture.CreateView();
    attachment.loadOp = wgpu::LoadOp::Clear;
    attachment.storeOp = wgpu::StoreOp::Store;
    attachment.clearValue = {background.x, background.y, background.z, 1.0};
    wgpu::RenderPassDescriptor pass_descriptor;
    pass_descriptor.colorAttachmentCount = 1;
    pass_descriptor.colorAttachments = &attachment;

    const wgpu::CommandEncoder encoder = gpu_.device().CreateCommandEncoder();
    const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&pass_descriptor);
    ImGui_ImplWGPU_RenderDrawData(ImGui::GetDrawData(), pass.Get());
    pass.End();
    const wgpu::CommandBuffer commands = encoder.Finish();
    gpu_.queue().Submit(1, &commands);
}

ExitCode Application::save_screenshot(const wgpu::Texture& texture, const std::string& path) {
    std::vector<std::uint8_t> pixels;
    std::string error;
    if (!render::read_rgba8(gpu_, texture, pixels, error)) {
        return fail(ExitCode::failed, "app.error.screenshot", {{"path", path}, {"detail", error}});
    }
    const std::uint32_t width = texture.GetWidth();
    const std::uint32_t height = texture.GetHeight();
    // The window is opaque; whatever alpha the frame left behind is not shown.
    for (std::size_t i = 3; i < pixels.size(); i += 4) {
        pixels[i] = 255;
    }
    if (!write_png(path, width, height, pixels)) {
        return fail(ExitCode::failed, "app.error.screenshot_write", {{"path", path}});
    }
    std::cout << tr_.format("app.screenshot.saved", {{"width", std::to_string(width)},
                                                     {"height", std::to_string(height)},
                                                     {"path", path}})
              << '\n';
    return ExitCode::ok;
}

ExitCode Application::loop() {
    const i18n::Language first_language = tr_.language();
    // 0: run until the window closes.
    int last_frame = 0;
    if (options_.smoke_test) {
        last_frame = smoke_test_frames;
    } else if (options_.screenshot) {
        last_frame = options_.frames;
    }
    int frame = 0;
    // Smoke test: the panels' dock nodes before the language switch, to compare after it.
    std::vector<ImGuiID> docks_before;
    while (!shell_.quit_requested()) {
        if (glfwWindowShouldClose(window_) == GLFW_TRUE) {
            // Unsaved changes: ask first, and keep the window open meanwhile.
            if (shell_.may_close()) {
                break;
            }
            glfwSetWindowShouldClose(window_, GLFW_FALSE);
        }
        glfwPollEvents();
        int width = 0;
        int height = 0;
        glfwGetFramebufferSize(window_, &width, &height);
        if (glfwGetWindowAttrib(window_, GLFW_ICONIFIED) != 0 || width <= 0 || height <= 0) {
            glfwWaitEvents();
            continue;
        }
        if (const float scale = ImGui_ImplGlfw_GetContentScaleForWindow(window_);
            scale != content_scale_ || shell_.settings().theme != shown_theme_ ||
            options_.ui_scale.value_or(shell_.settings().ui_scale) != shown_scale_) {
            content_scale_ = scale;
            apply_look();
        }
        const auto surface_width = static_cast<std::uint32_t>(width);
        const auto surface_height = static_cast<std::uint32_t>(height);
        if (surface_width != surface_config_.width || surface_height != surface_config_.height) {
            if (const std::string_view key = configure_surface(surface_width, surface_height);
                !key.empty()) {
                return fail(ExitCode::failed, key, {});
            }
        }

        wgpu::SurfaceTexture surface_texture;
        surface_.GetCurrentTexture(&surface_texture);
        switch (surface_texture.status) {
        case wgpu::SurfaceGetCurrentTextureStatus::SuccessOptimal:
        case wgpu::SurfaceGetCurrentTextureStatus::SuccessSuboptimal:
            break;
        case wgpu::SurfaceGetCurrentTextureStatus::Timeout:
        case wgpu::SurfaceGetCurrentTextureStatus::Outdated:
        case wgpu::SurfaceGetCurrentTextureStatus::Lost:
            if (const std::string_view key = configure_surface(surface_width, surface_height);
                !key.empty()) {
                return fail(ExitCode::failed, key, {});
            }
            continue;
        case wgpu::SurfaceGetCurrentTextureStatus::Error:
            return fail(ExitCode::failed, "app.error.surface", {});
        }

        ImGui_ImplWGPU_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        // The window can be resized between the surface check above and here; draw this frame
        // at the configured surface size, or its scissor rects overrun the surface texture.
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(static_cast<float>(surface_width) / io.DisplayFramebufferScale.x,
                                static_cast<float>(surface_height) / io.DisplayFramebufferScale.y);
        shell_.before_frame();
        ImGui::NewFrame();
        if (options_.smoke_test && frame == smoke_test_frames / 2) {
            // As drawn in the previous frame, before the switch.
            if (!shell_.panels_docked_in_language(docks_before)) {
                return fail(ExitCode::failed, "app.error.smoke_layout", {});
            }
            shell_.set_language(other_language(tr_.language()));
        }
        shell_.draw(gpu_);
        ImGui::Render();
        render_frame(surface_texture.texture);
        ++frame;
        if (options_.screenshot && frame == last_frame) {
            if (const ExitCode saved =
                    save_screenshot(surface_texture.texture, *options_.screenshot);
                saved != ExitCode::ok) {
                return saved;
            }
        }
        surface_.Present();
        // Not the instance's ProcessEvents(): that also waits for the solver's device, which is
        // busy for as long as a frame of the drape takes (LESSON-UI-001).
        gpu_.device().Tick();
        if (const std::vector<std::string> errors = gpu_.take_errors(); !errors.empty()) {
            return fail(ExitCode::failed, "app.error.gpu", {{"detail", errors.front()}});
        }
        if (frame == last_frame) {
            break;
        }
    }

    if (options_.smoke_test) {
        const std::string frames = std::to_string(frame);
        if (frame != last_frame) {
            return fail(ExitCode::failed, "app.error.smoke_test",
                        {{"frames", frames}, {"total", std::to_string(last_frame)}});
        }
        // After the switch: titles in the other language, same dock nodes.
        std::vector<ImGuiID> docks_after;
        if (tr_.language() == first_language || !shell_.panels_docked_in_language(docks_after) ||
            docks_after != docks_before) {
            return fail(ExitCode::failed, "app.error.smoke_layout", {});
        }
        std::cout << tr_.format("app.smoke_test.passed", {{"frames", frames}}) << '\n';
    }
    shell_.leave();
    return ExitCode::ok;
}

} // namespace

ExitCode run_application(i18n::Translator& tr, const Options& options) {
    glfwSetErrorCallback(on_glfw_error);
    Application application(tr, options);
    return application.run();
}

} // namespace fuail::app
