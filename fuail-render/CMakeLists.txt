# fuail-render: WebGPU through Dawn (D3). Headless-capable: no windowing or UI dependency.
add_library(fuail-render STATIC
    src/environment.cpp
    src/gpu.cpp
    src/shader_cache.cpp
    src/scene.cpp
    src/target.cpp)
add_library(fuail::render ALIAS fuail-render)

target_include_directories(fuail-render PUBLIC include)
target_link_libraries(fuail-render PUBLIC fuail::core dawn::webgpu_dawn)
fuail_first_party_options(fuail-render)
