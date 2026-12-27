# fuail-sim-gpu: the GPU cloth solver (D3, D5, ADR 0004). Links fuail-core and Dawn for compute
# only, so fuail-core itself never depends on Dawn (NFR-ENG-02).
set(shader_cpp ${CMAKE_CURRENT_BINARY_DIR}/vbd_wgsl.cpp)
add_custom_command(
    OUTPUT ${shader_cpp}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/vbd.wgsl -DOUTPUT=${shader_cpp}
            -DHEADER=embedded_shader.hpp -DNAMESPACE=fuail::sim::detail -DFUNCTION=vbd_wgsl
            -P ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
    DEPENDS vbd.wgsl ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
    COMMENT "Embedding vbd.wgsl"
    VERBATIM)

add_library(fuail-sim-gpu STATIC gpu_solver.cpp ${shader_cpp})
add_library(fuail::sim_gpu ALIAS fuail-sim-gpu)
target_include_directories(fuail-sim-gpu
    PUBLIC include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(fuail-sim-gpu PUBLIC fuail::core dawn::webgpu_dawn)
fuail_first_party_options(fuail-sim-gpu)
