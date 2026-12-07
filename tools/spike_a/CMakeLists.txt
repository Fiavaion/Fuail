# Spike A (M0): GPU cloth solver spike. Throwaway; M2 deletes this directory
# (docs/spikes/spike-a-gpu-solver.md).
set(spike_wgsl_sources)
foreach(shader IN ITEMS vbd_common vbd jacobi patch xpbd chebyshev)
    set(out ${CMAKE_CURRENT_BINARY_DIR}/${shader}_wgsl.cpp)
    add_custom_command(
        OUTPUT ${out}
        COMMAND ${CMAKE_COMMAND} -DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/${shader}.wgsl -DOUTPUT=${out}
                -DHEADER=${CMAKE_CURRENT_SOURCE_DIR}/vbd_gpu.hpp -DNAMESPACE=spike
                -DFUNCTION=${shader}_wgsl -P ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
        DEPENDS ${shader}.wgsl ${PROJECT_SOURCE_DIR}/cmake/embed_file.cmake
        VERBATIM)
    list(APPEND spike_wgsl_sources ${out})
endforeach()

add_library(spike-a-core STATIC cloth.cpp scenes.cpp vbd_cpu.cpp xpbd.cpp)
target_include_directories(spike-a-core PUBLIC .)
fuail_first_party_options(spike-a-core)

add_executable(spike-a main.cpp gpu_util.cpp vbd_gpu.cpp ${spike_wgsl_sources})
target_link_libraries(spike-a PRIVATE spike-a-core fuail::render)
fuail_first_party_options(spike-a)

add_executable(spike-a-tests spike_a_test.cpp)
target_link_libraries(spike-a-tests PRIVATE spike-a-core doctest::doctest_with_main)
fuail_first_party_options(spike-a-tests)
# Same doctest <ciso646> workaround as tests/unit.
target_compile_options(spike-a-tests PRIVATE "$<$<CXX_COMPILER_ID:Clang,AppleClang>:-Wno-#warnings>")

add_test(NAME spike-a.unit COMMAND spike-a-tests)
# GPU and CPU must agree to float rounding; skipped without an adapter. Ten frames: after release
# both scenes amplify rounding (parity --against cpu-perturbed diverges the same way CPU vs CPU).
add_test(NAME spike-a.gpu_cpu_parity COMMAND spike-a parity --scene cantilever --frames 10)
set_tests_properties(spike-a.gpu_cpu_parity PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 LABELS gpu)
# Spike A2: the same with Chebyshev acceleration on.
add_test(NAME spike-a.gpu_cpu_parity_chebyshev
         COMMAND spike-a parity --scene cantilever --frames 10 --init previous --rho 0.99)
set_tests_properties(spike-a.gpu_cpu_parity_chebyshev PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 120 LABELS gpu)
# Spike A3: Jacobi iterations with under-relaxation and Chebyshev acceleration.
add_test(NAME spike-a.gpu_cpu_parity_jacobi
         COMMAND spike-a parity --scene cantilever --frames 10 --init previous --jacobi yes
                 --gamma 0.7 --rho 0.95 --iterations 10)
set_tests_properties(spike-a.gpu_cpu_parity_jacobi PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 120 LABELS gpu)
# Spike A4: patch Gauss–Seidel; 16-vertex patches cut the cantilever's free part into three.
add_test(NAME spike-a.gpu_cpu_parity_patch
         COMMAND spike-a parity --scene cantilever --frames 10 --init previous --patch 16
                 --rho 0.95 --iterations 10)
set_tests_properties(spike-a.gpu_cpu_parity_patch PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 120 LABELS gpu)
# Short timing runs so CI logs show the solvers working on D3D12 (WARP) and Metal. Not the gate:
# CI GPUs are not T1 or T2.
foreach(method IN ITEMS vbd xpbd)
    add_test(NAME spike-a.bench_smoke_${method}
             COMMAND spike-a bench --method ${method} --sizes 100 --warmup 3 --timed 5)
    set_tests_properties(spike-a.bench_smoke_${method} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 600 LABELS gpu)
endforeach()
