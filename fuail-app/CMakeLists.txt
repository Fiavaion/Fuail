# fuail-app: the desktop shell, GLFW + Dear ImGui docking on fuail-render (D4).

# Dear ImGui, built from its unmodified sources with the GLFW and WebGPU (Dawn) backends.
add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_wgpu.cpp)
target_include_directories(imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_definitions(imgui PUBLIC
    IMGUI_IMPL_WEBGPU_BACKEND_DAWN
    IMGUI_DISABLE_OBSOLETE_FUNCTIONS
    IMGUI_DISABLE_DEMO_WINDOWS
    # Rendering is WebGPU only; stop glfw3.h pulling in OpenGL headers.
    GLFW_INCLUDE_NONE)
target_link_libraries(imgui PUBLIC dawn::webgpu_dawn glfw)
if(APPLE)
    # The backend's surface helper uses CAMetalLayer, so it must build as Objective-C++.
    set_source_files_properties(${imgui_SOURCE_DIR}/backends/imgui_impl_wgpu.cpp
        PROPERTIES COMPILE_OPTIONS "-x;objective-c++")
    target_link_libraries(imgui PUBLIC "-framework Cocoa" "-framework QuartzCore")
endif()

# The UI font, compiled in so it loads from a read-only install (NFR-UX-04, NFR-PLAT-05).
set(font_cpp ${CMAKE_CURRENT_BINARY_DIR}/generated/noto_sans_regular.cpp)
add_custom_command(
    OUTPUT ${font_cpp}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${noto_sans_SOURCE_DIR}/NotoSans-Regular.ttf
            -DOUTPUT=${font_cpp} -DHEADER=embedded_font.hpp -DNAMESPACE=fuail::app::detail
            -DFUNCTION=noto_sans_regular -P ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
    DEPENDS ${noto_sans_SOURCE_DIR}/NotoSans-Regular.ttf ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
    COMMENT "Embedding NotoSans-Regular.ttf"
    VERBATIM)

# The pattern window's editing logic: no ImGui, GLFW or Dawn, so tests/app can drive it headless.
add_library(fuail-editor STATIC
    src/editor/backgrounds.cpp
    src/editor/body.cpp
    src/editor/camera.cpp
    src/editor/drape.cpp
    src/editor/editor.cpp
    src/editor/fabrics.cpp
    src/editor/first_garment.cpp
    src/editor/fit_reader.cpp
    src/editor/keys.cpp
    src/editor/movement.cpp
    src/editor/overlay.cpp
    src/editor/paint.cpp
    src/editor/pattern_files.cpp
    src/editor/present.cpp
    src/editor/project_file.cpp
    src/editor/recovery.cpp
    src/editor/seams.cpp
    src/editor/settings.cpp
    src/editor/swatches.cpp
    src/editor/tutor.cpp
    src/editor/pictures_job.cpp
    src/editor/view.cpp
    src/editor/usd_job.cpp
    src/editor/walk.cpp
    src/screenshot.cpp)
if(WIN32)
    target_sources(fuail-editor PRIVATE src/editor/program_windows.cpp)
    target_compile_definitions(fuail-editor PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
else()
    target_sources(fuail-editor PRIVATE src/editor/program_posix.cpp)
endif()
target_include_directories(fuail-editor PUBLIC src)
target_link_libraries(fuail-editor PUBLIC fuail::core PRIVATE nlohmann_json::nlohmann_json)
fuail_first_party_options(fuail-editor)

add_executable(fuail-app
    src/main.cpp
    src/application.cpp
    src/avatar_panel.cpp
    src/background_pictures.cpp
    src/cloth_look.cpp
    src/fabric_panel.cpp
    src/fabric_photo_dialog.cpp
    src/fabric_tests_section.cpp
    src/first_garment_window.cpp
    src/fit_panel.cpp
    src/garment_panel.cpp
    src/key_input.cpp
    src/legend.cpp
    src/pattern_canvas.cpp
    src/pattern_dialogs.cpp
    src/pattern_print.cpp
    src/photo_dialogs.cpp
    src/properties_panel.cpp
    src/present_panel.cpp
    src/settings_dialog.cpp
    src/shell.cpp
    src/solver.cpp
    src/surface.cpp
    src/theme.cpp
    src/walk_panel.cpp
    ${font_cpp})
target_include_directories(fuail-app PRIVATE src)
target_link_libraries(fuail-app PRIVATE fuail-editor fuail::core fuail::sim_gpu fuail::render imgui
                                        glfw)
# Native file dialogs (src/file_dialog.hpp): Windows and macOS only; Linux is built for CI lint
# alone (D19) and has none.
if(WIN32)
    # The name comes from the one file that holds it.
    file(STRINGS ${PROJECT_SOURCE_DIR}/fuail-core/include/fuail/core/product.hpp display_name
         REGEX "display_name = " ENCODING UTF-8)
    string(REGEX REPLACE ".*\"(.*)\".*" "\\1" display_name "${display_name}")
    configure_file(windows/fuail-app.rc.in ${CMAKE_CURRENT_BINARY_DIR}/generated/fuail-app.rc @ONLY)
    target_sources(fuail-app PRIVATE src/file_dialog_windows.cpp
                                              src/image_import_windows.cpp
                                              ${CMAKE_CURRENT_BINARY_DIR}/generated/fuail-app.rc)
    # No console window beside the program's own; main() still writes to one it was started from.
    set_target_properties(fuail-app PROPERTIES WIN32_EXECUTABLE ON)
    target_link_options(fuail-app PRIVATE /ENTRY:mainCRTStartup)
    target_compile_definitions(fuail-app PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(fuail-app PRIVATE dwmapi ole32 shell32 uuid windowscodecs)
elseif(APPLE)
    # Objective-C++, which Clang takes from the .mm extension.
    target_sources(fuail-app PRIVATE src/file_dialog_macos.mm src/image_import_none.cpp)
    target_link_libraries(fuail-app PRIVATE "-framework AppKit" "-framework UniformTypeIdentifiers")
else()
    target_sources(fuail-app PRIVATE src/file_dialog_none.cpp src/image_import_none.cpp)
endif()
fuail_first_party_options(fuail-app)
