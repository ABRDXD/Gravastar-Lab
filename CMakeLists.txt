cmake_minimum_required(VERSION 3.25)
project(GravastarLab VERSION 0.1.0 LANGUAGES CXX)

option(GRAVASTAR_SANITIZERS "Enable address and undefined-behavior sanitizers" OFF)
option(GRAVASTAR_GYOTO_REFERENCE "Build optional GPL GYOTO reference executable" OFF)
option(GRAVASTAR_DESKTOP "Build Vulkan compute, GLFW window and desktop studio targets" OFF)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(gravastar_geometry src/geometry/geometry.cpp src/geometry/angular.cpp src/geometry/core.cpp)
target_include_directories(gravastar_geometry PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(gravastar_geometry PUBLIC cxx_std_20)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(gravastar_geometry PUBLIC
        -Wall -Wextra -Wpedantic -fno-fast-math -ffp-contract=off)
    if(GRAVASTAR_SANITIZERS)
        target_compile_options(gravastar_geometry PUBLIC
            -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(gravastar_geometry PUBLIC -fsanitize=address,undefined)
    endif()
elseif(GRAVASTAR_SANITIZERS)
    message(FATAL_ERROR "GRAVASTAR_SANITIZERS requires GCC or Clang")
endif()


add_executable(gravastar_benchmark src/experiments/benchmark.cpp)
target_link_libraries(gravastar_benchmark PRIVATE gravastar_geometry)

add_library(gravastar_optics src/optics/ray.cpp src/optics/chart.cpp src/optics/core_chart.cpp
    src/optics/background.cpp)
target_link_libraries(gravastar_optics PUBLIC gravastar_geometry)

find_package(nlohmann_json 3.12.0 EXACT REQUIRED)
add_executable(gravastar_ray_benchmark src/experiments/ray_benchmark.cpp)
target_link_libraries(gravastar_ray_benchmark PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
target_compile_definitions(gravastar_ray_benchmark PRIVATE
    GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
    GRAVASTAR_BUILD_TYPE="${CMAKE_BUILD_TYPE}")
add_executable(gravastar_angular_benchmark src/experiments/angular_benchmark.cpp)
target_link_libraries(gravastar_angular_benchmark PRIVATE gravastar_geometry nlohmann_json::nlohmann_json)
target_compile_definitions(gravastar_angular_benchmark PRIVATE
    GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
    GRAVASTAR_BUILD_TYPE="${CMAKE_BUILD_TYPE}")
add_executable(gravastar_trace src/experiments/trace.cpp)
target_link_libraries(gravastar_trace PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
target_compile_definitions(gravastar_trace PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
add_executable(gravastar_sampling src/experiments/sampling.cpp)
target_link_libraries(gravastar_sampling PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
target_compile_definitions(gravastar_sampling PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
add_executable(gravastar_convergence src/experiments/convergence.cpp)
target_link_libraries(gravastar_convergence PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
target_compile_definitions(gravastar_convergence PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
add_executable(gravastar_validate src/experiments/validate.cpp)
target_link_libraries(gravastar_validate PRIVATE gravastar_geometry nlohmann_json::nlohmann_json)
target_compile_definitions(gravastar_validate PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
# Deterministic timeline, resumable frame sequence and FFmpeg encoding. The
# recorder takes frames from a caller-supplied source and links no renderer.
# LodePNG (zlib licence, vendored and pinned, THIRD_PARTY.md) for PNG frames.
add_library(gravastar_png STATIC third_party/lodepng/lodepng.cpp)
target_include_directories(gravastar_png SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lodepng")
target_compile_features(gravastar_png PUBLIC cxx_std_20)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(gravastar_png PRIVATE -w)
endif()

add_library(gravastar_recording src/recording/recorder.cpp src/recording/image_io.cpp)
target_include_directories(gravastar_recording PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(gravastar_recording PUBLIC cxx_std_20)
target_link_libraries(gravastar_recording PUBLIC nlohmann_json::nlohmann_json PRIVATE gravastar_png)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(gravastar_recording PRIVATE -Wall -Wextra -Wpedantic)
    if(GRAVASTAR_SANITIZERS)
        target_compile_options(gravastar_recording PUBLIC
            -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(gravastar_recording PUBLIC -fsanitize=address,undefined)
    endif()
endif()

# Display looks: light data of traced rays to colours (docs/LOOKS.md). CPU only.
add_library(gravastar_looks src/rendering/looks.cpp src/rendering/effects.cpp
    src/rendering/gas.cpp)
find_package(Threads REQUIRED)
target_link_libraries(gravastar_looks PUBLIC gravastar_optics nlohmann_json::nlohmann_json
    PRIVATE Threads::Threads)

add_executable(gravastar_tools tools/project.cpp)
target_link_libraries(gravastar_tools PRIVATE gravastar_geometry nlohmann_json::nlohmann_json)
target_compile_definitions(gravastar_tools PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")

include(CTest)
if(BUILD_TESTING)
    add_executable(gravastar_looks_tests tests/looks_tests.cpp)
    target_link_libraries(gravastar_looks_tests PRIVATE gravastar_looks)
    target_compile_definitions(gravastar_looks_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME looks COMMAND gravastar_looks_tests)
    set_tests_properties(looks PROPERTIES TIMEOUT 300 LABELS optics)
    add_executable(gravastar_event_optics_tests tests/event_optics_tests.cpp)
    target_link_libraries(gravastar_event_optics_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_event_optics_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME event_optics COMMAND gravastar_event_optics_tests)
    set_tests_properties(event_optics PROPERTIES TIMEOUT 300 LABELS optics)
    add_executable(gravastar_critical_optics_tests tests/critical_optics_tests.cpp)
    target_link_libraries(gravastar_critical_optics_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_critical_optics_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME critical_optics COMMAND gravastar_critical_optics_tests)
    set_tests_properties(critical_optics PROPERTIES TIMEOUT 300 LABELS optics)
    add_executable(gravastar_shell_turning_tests tests/shell_turning_tests.cpp)
    target_link_libraries(gravastar_shell_turning_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_shell_turning_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME shell_turning COMMAND gravastar_shell_turning_tests)
    set_tests_properties(shell_turning PROPERTIES TIMEOUT 300 LABELS optics)
    add_executable(gravastar_ray_family_tests tests/ray_family_tests.cpp)
    target_link_libraries(gravastar_ray_family_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_ray_family_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME ray_families COMMAND gravastar_ray_family_tests)
    set_tests_properties(ray_families PROPERTIES TIMEOUT 600 LABELS optics)
    add_executable(gravastar_emission_tests tests/emission_tests.cpp)
    target_link_libraries(gravastar_emission_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_emission_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME emission COMMAND gravastar_emission_tests)
    set_tests_properties(emission PROPERTIES TIMEOUT 300 LABELS optics)
    add_executable(gravastar_background_tests tests/background_tests.cpp)
    target_link_libraries(gravastar_background_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_background_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME background COMMAND gravastar_background_tests)
    set_tests_properties(background PROPERTIES TIMEOUT 300 LABELS optics)
    add_executable(gravastar_stereographic_tests tests/stereographic_tests.cpp)
    target_link_libraries(gravastar_stereographic_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    add_test(NAME stereographic_closed_form COMMAND gravastar_stereographic_tests)
    set_tests_properties(stereographic_closed_form PROPERTIES TIMEOUT 120 LABELS optics)
    add_executable(gravastar_core_cli_tests tests/core_cli_tests.cpp)
    target_link_libraries(gravastar_core_cli_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_core_cli_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME core_cli COMMAND gravastar_core_cli_tests $<TARGET_FILE:gravastar_trace>)
    set_tests_properties(core_cli PROPERTIES TIMEOUT 300 LABELS optics)
    add_executable(gravastar_core_chart_tests tests/core_chart_tests.cpp)
    target_link_libraries(gravastar_core_chart_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_core_chart_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME core_chart COMMAND gravastar_core_chart_tests)
    set_tests_properties(core_chart PROPERTIES TIMEOUT 300 LABELS optics)
    add_executable(gravastar_core_optics_tests tests/core_optics_tests.cpp)
    target_link_libraries(gravastar_core_optics_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_core_optics_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME core_optics COMMAND gravastar_core_optics_tests)
    set_tests_properties(core_optics PROPERTIES TIMEOUT 300 LABELS optics)
    add_executable(gravastar_core_geometry_tests tests/core_geometry_tests.cpp)
    target_link_libraries(gravastar_core_geometry_tests PRIVATE gravastar_geometry nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_core_geometry_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME core_geometry COMMAND gravastar_core_geometry_tests)
    set_tests_properties(core_geometry PROPERTIES TIMEOUT 300 LABELS scientific)
    add_executable(gravastar_angular_optics_tests tests/angular_optics_tests.cpp)
    target_link_libraries(gravastar_angular_optics_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_angular_optics_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME angular_optics COMMAND gravastar_angular_optics_tests)
    set_tests_properties(angular_optics PROPERTIES TIMEOUT 300 LABELS optics)
    add_executable(gravastar_angular_reference_tests tests/angular_reference_tests.cpp)
    target_link_libraries(gravastar_angular_reference_tests PRIVATE gravastar_geometry nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_angular_reference_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME angular_reference COMMAND gravastar_angular_reference_tests)
    set_tests_properties(angular_reference PROPERTIES TIMEOUT 300 LABELS scientific)
    add_executable(gravastar_angular_geometry_tests tests/angular_geometry_tests.cpp)
    target_link_libraries(gravastar_angular_geometry_tests PRIVATE gravastar_geometry nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_angular_geometry_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME angular_geometry COMMAND gravastar_angular_geometry_tests)
    set_tests_properties(angular_geometry PROPERTIES TIMEOUT 300 LABELS scientific)
    add_executable(gravastar_axis_chart_tests tests/axis_chart_tests.cpp)
    target_link_libraries(gravastar_axis_chart_tests PRIVATE gravastar_geometry nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_axis_chart_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME axis_chart_preflight COMMAND gravastar_axis_chart_tests)
    set_tests_properties(axis_chart_preflight PROPERTIES TIMEOUT 180 LABELS scientific)
    add_executable(gravastar_sampling_tests tests/sampling_tests.cpp)
    target_link_libraries(gravastar_sampling_tests PRIVATE gravastar_optics)
    add_test(NAME optics_sampling COMMAND gravastar_sampling_tests)
    set_tests_properties(optics_sampling PROPERTIES TIMEOUT 30 LABELS optics)
    add_executable(gravastar_sampling_cli_tests tests/sampling_cli_tests.cpp)
    target_link_libraries(gravastar_sampling_cli_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_sampling_cli_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME optics_sampling_cli COMMAND gravastar_sampling_cli_tests
        $<TARGET_FILE:gravastar_sampling> $<TARGET_FILE:gravastar_trace>)
    set_tests_properties(optics_sampling_cli PROPERTIES TIMEOUT 180 LABELS optics)
    add_executable(gravastar_convergence_cli_tests tests/convergence_cli_tests.cpp)
    target_link_libraries(gravastar_convergence_cli_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_convergence_cli_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME convergence_cli COMMAND gravastar_convergence_cli_tests
        $<TARGET_FILE:gravastar_convergence> $<TARGET_FILE:gravastar_trace>)
    set_tests_properties(convergence_cli PROPERTIES TIMEOUT 180 LABELS optics)
    add_executable(gravastar_optics_tests tests/optics_tests.cpp)
    target_link_libraries(gravastar_optics_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_optics_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME optics_reference COMMAND gravastar_optics_tests)
    set_tests_properties(optics_reference PROPERTIES TIMEOUT 300 LABELS optics)
    add_test(NAME optics_help COMMAND gravastar_trace --help)
    add_executable(gravastar_optics_cli_tests tests/optics_cli_tests.cpp)
    target_link_libraries(gravastar_optics_cli_tests PRIVATE gravastar_optics nlohmann_json::nlohmann_json)
    target_compile_definitions(gravastar_optics_cli_tests PRIVATE GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME optics_cli COMMAND gravastar_optics_cli_tests $<TARGET_FILE:gravastar_trace>)
    set_tests_properties(optics_cli PROPERTIES TIMEOUT 600 LABELS optics)
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        # Unoptimized run measured 680 s (58/58 pass) on 2026-11-23.
        set_tests_properties(optics_cli PROPERTIES TIMEOUT 1500)
    endif()
    add_executable(gravastar_validation_failures tests/validation_failures.cpp)
    target_link_libraries(gravastar_validation_failures PRIVATE gravastar_geometry nlohmann_json::nlohmann_json)
    add_test(NAME validation_failure_isolation COMMAND gravastar_validation_failures
        $<TARGET_FILE:gravastar_validate> ${CMAKE_CURRENT_SOURCE_DIR})
    set_tests_properties(validation_failure_isolation PROPERTIES TIMEOUT 300)
    add_test(NAME tools_migration COMMAND gravastar_tools self-test)
    add_test(NAME cpp20_language_policy COMMAND gravastar_tools language-policy)
    add_test(NAME rotating_geometry COMMAND gravastar_validate
        --output results/local/ctest_rotating.json)
    set_tests_properties(rotating_geometry PROPERTIES TIMEOUT 300 LABELS scientific)
    add_executable(gravastar_reference_tests tests/reference_tests.cpp)
    target_link_libraries(gravastar_reference_tests PRIVATE gravastar_geometry)
    add_test(NAME reference_migration COMMAND gravastar_reference_tests)
    set_tests_properties(reference_migration PROPERTIES TIMEOUT 180)
    add_executable(gravastar_geometry_tests tests/cpp_geometry.cpp)
    target_link_libraries(gravastar_geometry_tests PRIVATE gravastar_geometry)
    add_test(NAME geometry_unit COMMAND gravastar_geometry_tests)
    add_test(NAME benchmark_help COMMAND gravastar_benchmark --help)
    add_test(NAME benchmark_shell_endpoint COMMAND gravastar_benchmark
        evaluate toy 1 0.875 0.5 1.5 1.8 1.5 1.2 shell)
    add_test(NAME benchmark_reject_axis COMMAND gravastar_benchmark
        evaluate toy 1 0.875 0.5 1 2 1.5 0)
    set_tests_properties(benchmark_reject_axis PROPERTIES WILL_FAIL TRUE)
endif()

# --- Optional Vulkan compute and desktop presentation ---
# Off by default so headless scientific builds need no graphics stack.
# Vulkan headers 1.4.321 and GLFW 3.4 are vendored; see THIRD_PARTY.md.
if(GRAVASTAR_DESKTOP)
    find_program(GLSLC_EXECUTABLE glslc REQUIRED)
    set(GRAVASTAR_SPV_DIR "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    file(MAKE_DIRECTORY "${GRAVASTAR_SPV_DIR}")

    set(GRAVASTAR_PRESENTATION_SPV "${GRAVASTAR_SPV_DIR}/gravastar_presentation.spv")
    add_custom_command(
        OUTPUT "${GRAVASTAR_PRESENTATION_SPV}"
        COMMAND "${GLSLC_EXECUTABLE}" -O
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_presentation.comp"
            -o "${GRAVASTAR_PRESENTATION_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_presentation.comp"
        VERBATIM)
    add_custom_target(gravastar_presentation_shader DEPENDS "${GRAVASTAR_PRESENTATION_SPV}")

    # FP32 GLSL metric kernel; compared with the CPU double-precision evaluator.
    set(GRAVASTAR_METRIC_SPV "${GRAVASTAR_SPV_DIR}/gravastar_metric.spv")
    add_custom_command(
        OUTPUT "${GRAVASTAR_METRIC_SPV}"
        COMMAND "${GLSLC_EXECUTABLE}" -O
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_metric.comp"
            -o "${GRAVASTAR_METRIC_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_metric.comp"
        VERBATIM)
    add_custom_target(gravastar_metric_shader DEPENDS "${GRAVASTAR_METRIC_SPV}")

    # FP32 fixed-step RK4 geodesic kernel (includes gravastar_physics.glsl).
    set(GRAVASTAR_GEODESIC_SPV "${GRAVASTAR_SPV_DIR}/gravastar_geodesic.spv")
    add_custom_command(
        OUTPUT "${GRAVASTAR_GEODESIC_SPV}"
        COMMAND "${GLSLC_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/shaders" -O
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_geodesic.comp"
            -o "${GRAVASTAR_GEODESIC_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_geodesic.comp"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_physics.glsl"
        VERBATIM)
    add_custom_target(gravastar_geodesic_shader DEPENDS "${GRAVASTAR_GEODESIC_SPV}")

    # Phase D precision study kernel, built as FP32, FP64 and mixed.
    set(GRAVASTAR_PRECISION32_SPV "${GRAVASTAR_SPV_DIR}/gravastar_precision32.spv")
    set(GRAVASTAR_PRECISION64_SPV "${GRAVASTAR_SPV_DIR}/gravastar_precision64.spv")
    set(GRAVASTAR_PRECISIONMIXED_SPV "${GRAVASTAR_SPV_DIR}/gravastar_precision_mixed.spv")
    foreach(variant 32 64 MIXED)
        if(variant STREQUAL "64")
            set(define -DGRAVASTAR_FP64)
        elseif(variant STREQUAL "MIXED")
            set(define -DGRAVASTAR_MIXED)
        else()
            set(define)
        endif()
        add_custom_command(
            OUTPUT "${GRAVASTAR_PRECISION${variant}_SPV}"
            COMMAND "${GLSLC_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/shaders" -O ${define}
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_precision.comp"
                -o "${GRAVASTAR_PRECISION${variant}_SPV}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_precision.comp"
                    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_stereographic.glsl"
            VERBATIM)
    endforeach()
    set(GRAVASTAR_VIEW_SPV "${GRAVASTAR_SPV_DIR}/gravastar_view.spv")
    add_custom_command(
        OUTPUT "${GRAVASTAR_VIEW_SPV}"
        COMMAND "${GLSLC_EXECUTABLE}" -O "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_view.comp"
            -o "${GRAVASTAR_VIEW_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_view.comp"
        VERBATIM)
    add_custom_target(gravastar_view_shader DEPENDS "${GRAVASTAR_VIEW_SPV}")
    set(GRAVASTAR_TRACE64_SPV "${GRAVASTAR_SPV_DIR}/gravastar_trace64.spv")
    add_custom_command(
        OUTPUT "${GRAVASTAR_TRACE64_SPV}"
        COMMAND "${GLSLC_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/shaders" -O -DGRAVASTAR_FP64
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_trace.comp" -o "${GRAVASTAR_TRACE64_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_trace.comp"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_stereographic.glsl"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_core.glsl"
        VERBATIM)
    set(GRAVASTAR_TRACE32_SPV "${GRAVASTAR_SPV_DIR}/gravastar_trace32.spv")
    add_custom_command(
        OUTPUT "${GRAVASTAR_TRACE32_SPV}"
        COMMAND "${GLSLC_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/shaders" -O
            "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_trace.comp" -o "${GRAVASTAR_TRACE32_SPV}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_trace.comp"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_stereographic.glsl"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_core.glsl"
        VERBATIM)
    # Core-chart builds of the same kernel; GpuTracer loads them from next to
    # the angular builds (gravastar_trace_coreNN.spv).
    foreach(bits 64 32)
        set(core_spv "${GRAVASTAR_SPV_DIR}/gravastar_trace_core${bits}.spv")
        set(core_flags -DGRAVASTAR_CORE_CHART)
        if(bits EQUAL 64)
            list(APPEND core_flags -DGRAVASTAR_FP64)
        endif()
        add_custom_command(
            OUTPUT "${core_spv}"
            COMMAND "${GLSLC_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/shaders" -O ${core_flags}
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_trace.comp" -o "${core_spv}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_trace.comp"
                    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_stereographic.glsl"
                    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_core.glsl"
            VERBATIM)
        list(APPEND GRAVASTAR_TRACE_CORE_SPVS "${core_spv}")
        # Angular build that also sums a thick gas disk along the path.
        set(gas_spv "${GRAVASTAR_SPV_DIR}/gravastar_trace_gas${bits}.spv")
        set(gas_flags -DGRAVASTAR_GAS)
        if(bits EQUAL 64)
            list(APPEND gas_flags -DGRAVASTAR_FP64)
        endif()
        add_custom_command(
            OUTPUT "${gas_spv}"
            COMMAND "${GLSLC_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/shaders" -O ${gas_flags}
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_trace.comp" -o "${gas_spv}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_trace.comp"
                    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_gas.glsl"
                    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_stereographic.glsl"
                    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gravastar_core.glsl"
            VERBATIM)
        list(APPEND GRAVASTAR_TRACE_CORE_SPVS "${gas_spv}")
    endforeach()
    add_custom_target(gravastar_trace_shader DEPENDS "${GRAVASTAR_TRACE64_SPV}" "${GRAVASTAR_TRACE32_SPV}"
        ${GRAVASTAR_TRACE_CORE_SPVS})
    add_custom_target(gravastar_precision_shaders
        DEPENDS "${GRAVASTAR_PRECISION32_SPV}" "${GRAVASTAR_PRECISION64_SPV}"
                "${GRAVASTAR_PRECISIONMIXED_SPV}")

    add_library(gravastar_vulkan
        src/rendering/vulkan/ComputeContext.cpp
        src/rendering/vulkan/WindowRenderer.cpp)
    target_include_directories(gravastar_vulkan PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/include>)
    target_compile_features(gravastar_vulkan PUBLIC cxx_std_20)
    target_link_libraries(gravastar_vulkan PRIVATE ${CMAKE_DL_LIBS} gravastar_imgui)

    enable_language(C)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
    set(GLFW_LIBRARY_TYPE STATIC CACHE STRING "" FORCE)
    add_subdirectory(third_party/glfw "${CMAKE_CURRENT_BINARY_DIR}/third_party/glfw" EXCLUDE_FROM_ALL)

    # Dear ImGui 1.93.0 and ImPlot 1.1, vendored and pinned (THIRD_PARTY.md).
    # Upstream code keeps its own warnings out of our warning-free policy.
    add_library(gravastar_imgui STATIC
        third_party/imgui/imgui.cpp third_party/imgui/imgui_draw.cpp
        third_party/imgui/imgui_tables.cpp third_party/imgui/imgui_widgets.cpp
        third_party/imgui/imgui_demo.cpp
        third_party/imgui/backends/imgui_impl_glfw.cpp
        third_party/imgui/backends/imgui_impl_vulkan.cpp
        third_party/implot/implot.cpp third_party/implot/implot_items.cpp)
    target_include_directories(gravastar_imgui SYSTEM PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui/backends"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/implot"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/include")
    # Demo windows compiled out; Vulkan entry points are loaded at run time
    # through the project's own loader, never linked.
    target_compile_definitions(gravastar_imgui PUBLIC
        IMGUI_DISABLE_DEMO_WINDOWS IMGUI_IMPL_VULKAN_NO_PROTOTYPES)
    target_link_libraries(gravastar_imgui PUBLIC glfw)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(gravastar_imgui PRIVATE -w)
    endif()

    # GPU tracer with CPU fallback (physics on top of the headless GPU layer).
    add_library(gravastar_gpu_optics src/rendering/GpuTracer.cpp src/rendering/careful.cpp)
    target_link_libraries(gravastar_gpu_optics PUBLIC gravastar_vulkan gravastar_looks gravastar_optics
        nlohmann_json::nlohmann_json)

    # Fast maths for the glowing looks, with risky rays redone (docs/EDGE_STUDY.md).
    add_library(gravastar_careful_looks src/rendering/careful_looks.cpp)
    target_link_libraries(gravastar_careful_looks PUBLIC gravastar_gpu_optics gravastar_looks)

    # High-quality pictures, for the studio's Render button and gravastar_still.
    add_library(gravastar_stills src/rendering/still.cpp)
    target_link_libraries(gravastar_stills PUBLIC gravastar_gpu_optics gravastar_careful_looks
        gravastar_looks gravastar_recording)

    add_library(gravastar_platform src/platform/Window.cpp)
    target_include_directories(gravastar_platform PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/include>)
    target_compile_features(gravastar_platform PUBLIC cxx_std_20)
    target_link_libraries(gravastar_platform PUBLIC glfw)

    add_executable(gravastar_studio tools/gravastar_studio.cpp tools/studio_render.cpp
        tools/studio_panels.cpp)
    target_link_libraries(gravastar_studio PRIVATE gravastar_stills gravastar_platform gravastar_imgui)
    target_compile_definitions(gravastar_studio PRIVATE
        GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
        GRAVASTAR_PRESENTATION_SHADER="${GRAVASTAR_PRESENTATION_SPV}"
        GRAVASTAR_VIEW_SHADER="${GRAVASTAR_VIEW_SPV}"
        GRAVASTAR_TRACE64_SPV="${GRAVASTAR_TRACE64_SPV}"
        GRAVASTAR_TRACE32_SPV="${GRAVASTAR_TRACE32_SPV}")
    add_dependencies(gravastar_studio gravastar_presentation_shader gravastar_view_shader
        gravastar_trace_shader)

    add_executable(gravastar_still tools/gravastar_still.cpp)
    target_link_libraries(gravastar_still PRIVATE gravastar_stills)
    target_compile_definitions(gravastar_still PRIVATE
        GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
        GRAVASTAR_TRACE64_SPV="${GRAVASTAR_TRACE64_SPV}"
        GRAVASTAR_TRACE32_SPV="${GRAVASTAR_TRACE32_SPV}")
    add_dependencies(gravastar_still gravastar_trace_shader)

    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        foreach(target gravastar_vulkan gravastar_gpu_optics gravastar_looks gravastar_stills
                gravastar_still gravastar_platform gravastar_studio)
            target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
            # PUBLIC so executables linking these libraries get the runtime too.
            if(GRAVASTAR_SANITIZERS)
                target_compile_options(${target} PUBLIC
                    -fsanitize=address,undefined -fno-omit-frame-pointer)
                target_link_options(${target} PUBLIC -fsanitize=address,undefined)
            endif()
        endforeach()
    endif()

    if(BUILD_TESTING)
        add_executable(gravastar_vulkan_audit tests/vulkan_device_audit.cpp)
        target_link_libraries(gravastar_vulkan_audit PRIVATE gravastar_vulkan)
        add_test(NAME vulkan_device_audit COMMAND gravastar_vulkan_audit)
        add_executable(gravastar_memory_choice_tests tests/memory_choice_tests.cpp)
        target_link_libraries(gravastar_memory_choice_tests PRIVATE gravastar_vulkan)
        add_test(NAME memory_choice COMMAND gravastar_memory_choice_tests)
        add_executable(gravastar_vulkan_metric_test tests/vulkan_metric_comparison.cpp)
        target_link_libraries(gravastar_vulkan_metric_test PRIVATE gravastar_vulkan gravastar_geometry)
        target_compile_definitions(gravastar_vulkan_metric_test PRIVATE
            GRAVASTAR_METRIC_SPV="${GRAVASTAR_METRIC_SPV}")
        add_dependencies(gravastar_vulkan_metric_test gravastar_metric_shader)
        add_test(NAME vulkan_metric_fp32 COMMAND gravastar_vulkan_metric_test)
        add_executable(gravastar_vulkan_ray_test tests/vulkan_ray_comparison.cpp)
        target_link_libraries(gravastar_vulkan_ray_test PRIVATE gravastar_vulkan gravastar_geometry)
        target_compile_definitions(gravastar_vulkan_ray_test PRIVATE
            GRAVASTAR_GEODESIC_SPV="${GRAVASTAR_GEODESIC_SPV}"
            # Measured 2026-11-23, RTX 3050: worst 5.31e-5 over the four rays
            # (identical across runs). Ceiling is about twice that.
            GRAVASTAR_GPU_TURNING_TOLERANCE=1e-4)
        add_dependencies(gravastar_vulkan_ray_test gravastar_geodesic_shader)
        add_test(NAME vulkan_ray_fp32 COMMAND gravastar_vulkan_ray_test)
        add_executable(gravastar_gpu_precision src/experiments/gpu_precision.cpp)
        target_include_directories(gravastar_gpu_precision PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
        target_link_libraries(gravastar_gpu_precision PRIVATE gravastar_vulkan gravastar_optics
            nlohmann_json::nlohmann_json)
        target_compile_definitions(gravastar_gpu_precision PRIVATE
            GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
            GRAVASTAR_PRECISION32_SPV="${GRAVASTAR_PRECISION32_SPV}"
            GRAVASTAR_PRECISION64_SPV="${GRAVASTAR_PRECISION64_SPV}"
            GRAVASTAR_PRECISIONMIXED_SPV="${GRAVASTAR_PRECISIONMIXED_SPV}")
        add_dependencies(gravastar_gpu_precision gravastar_precision_shaders)
        add_executable(gravastar_gpu_trace src/experiments/gpu_trace.cpp)
        target_link_libraries(gravastar_gpu_trace PRIVATE gravastar_gpu_optics)
        target_compile_definitions(gravastar_gpu_trace PRIVATE
            GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
            GRAVASTAR_TRACE64_SPV="${GRAVASTAR_TRACE64_SPV}"
            GRAVASTAR_TRACE32_SPV="${GRAVASTAR_TRACE32_SPV}")
        add_dependencies(gravastar_gpu_trace gravastar_trace_shader)
        # FP32 with FP64 edge re-traces against full FP64 (docs/EDGE_STUDY.md).
        add_executable(gravastar_edge_study src/experiments/edge_study.cpp)
        target_link_libraries(gravastar_edge_study PRIVATE gravastar_gpu_optics)
        target_compile_definitions(gravastar_edge_study PRIVATE
            GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
            GRAVASTAR_TRACE64_SPV="${GRAVASTAR_TRACE64_SPV}"
            GRAVASTAR_TRACE32_SPV="${GRAVASTAR_TRACE32_SPV}")
        add_dependencies(gravastar_edge_study gravastar_trace_shader)
        # The same in the finished looks, with several rays per pixel, over frames.
        add_executable(gravastar_look_study src/experiments/look_study.cpp)
        target_link_libraries(gravastar_look_study PRIVATE gravastar_careful_looks)
        target_compile_definitions(gravastar_look_study PRIVATE
            GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
            GRAVASTAR_TRACE64_SPV="${GRAVASTAR_TRACE64_SPV}"
            GRAVASTAR_TRACE32_SPV="${GRAVASTAR_TRACE32_SPV}")
        add_dependencies(gravastar_look_study gravastar_trace_shader)
        # Recording on the real renderer (docs/RECORDING.md). The smoke job is
        # recorded in two parts, encoded, then frames are re-rendered from
        # scratch and must match the resumed job byte for byte.
        add_executable(gravastar_record tools/gravastar_record.cpp)
        target_link_libraries(gravastar_record PRIVATE gravastar_stills gravastar_gpu_optics gravastar_recording)
        target_compile_definitions(gravastar_record PRIVATE
            GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
            GRAVASTAR_TRACE64_SPV="${GRAVASTAR_TRACE64_SPV}"
            GRAVASTAR_TRACE32_SPV="${GRAVASTAR_TRACE32_SPV}")
        add_dependencies(gravastar_record gravastar_trace_shader)
        set(GRAVASTAR_RECORD_SMOKE "${CMAKE_CURRENT_BINARY_DIR}/recording-smoke")
        add_test(NAME recording_gpu_clean COMMAND "${CMAKE_COMMAND}" -E rm -rf "${GRAVASTAR_RECORD_SMOKE}")
        add_test(NAME recording_gpu_part1 COMMAND gravastar_record
            --spec benchmarks/recording_smoke_v1.json --job "${GRAVASTAR_RECORD_SMOKE}" --max-frames 3)
        add_test(NAME recording_gpu_part2 COMMAND gravastar_record
            --spec benchmarks/recording_smoke_v1.json --job "${GRAVASTAR_RECORD_SMOKE}" --encode)
        add_test(NAME recording_gpu_verify COMMAND gravastar_record
            --spec benchmarks/recording_smoke_v1.json --job "${GRAVASTAR_RECORD_SMOKE}"
            --verify 0,2,3,7 --check)
        set_tests_properties(recording_gpu_clean PROPERTIES FIXTURES_SETUP record_clean LABELS recording)
        set_tests_properties(recording_gpu_part1 PROPERTIES FIXTURES_REQUIRED record_clean
            FIXTURES_SETUP record_part1 LABELS recording)
        set_tests_properties(recording_gpu_part2 PROPERTIES FIXTURES_REQUIRED "record_clean;record_part1"
            FIXTURES_SETUP record_part2 PASS_REGULAR_EXPRESSION "video .*: 64x36, 60/1 fps, 8 frames"
            LABELS recording)
        set_tests_properties(recording_gpu_verify PROPERTIES
            FIXTURES_REQUIRED "record_clean;record_part1;record_part2" LABELS recording)
        # The same round trip in the gold look with thick, turning gas.
        set(GRAVASTAR_LOOK_SMOKE "${CMAKE_CURRENT_BINARY_DIR}/recording-look-smoke")
        add_test(NAME recording_look_clean COMMAND "${CMAKE_COMMAND}" -E rm -rf "${GRAVASTAR_LOOK_SMOKE}")
        add_test(NAME recording_look_part1 COMMAND gravastar_record
            --spec benchmarks/recording_look_smoke_v1.json --job "${GRAVASTAR_LOOK_SMOKE}" --max-frames 2)
        add_test(NAME recording_look_part2 COMMAND gravastar_record
            --spec benchmarks/recording_look_smoke_v1.json --job "${GRAVASTAR_LOOK_SMOKE}" --encode)
        add_test(NAME recording_look_verify COMMAND gravastar_record
            --spec benchmarks/recording_look_smoke_v1.json --job "${GRAVASTAR_LOOK_SMOKE}"
            --verify 0,1,3 --check)
        set_tests_properties(recording_look_clean PROPERTIES FIXTURES_SETUP look_clean LABELS recording)
        set_tests_properties(recording_look_part1 PROPERTIES FIXTURES_REQUIRED look_clean
            FIXTURES_SETUP look_part1 LABELS recording)
        set_tests_properties(recording_look_part2 PROPERTIES FIXTURES_REQUIRED "look_clean;look_part1"
            FIXTURES_SETUP look_part2 PASS_REGULAR_EXPRESSION "video .*: 96x54, 30/1 fps, 4 frames"
            LABELS recording)
        set_tests_properties(recording_look_verify PROPERTIES
            FIXTURES_REQUIRED "look_clean;look_part1;look_part2" LABELS recording)
        add_test(NAME gpu_trace_vs_cpu COMMAND gravastar_gpu_trace --compare-cpu --check
            --summary --config benchmarks/optics_keplerian_stars_v1.json --resolution-scale 2
            --output results/local/gpu_trace_ctest.json)
        # Kerr runs the same kernel with zero shell radii; a family mix-up showed
        # up only there (3977 mismatched outcomes before the fix).
        add_test(NAME gpu_trace_vs_cpu_kerr COMMAND gravastar_gpu_trace --compare-cpu --check
            --summary --config benchmarks/optics_keplerian_kerr_stars_v1.json --resolution-scale 2
            --output results/local/gpu_trace_kerr_ctest.json)
        # Loose event tolerance (1e-2): roots often fall in the last bisection
        # interval of a step, where the kernel used to drop the hit (fixed
        # 2026-11-25). The old kernel failed both: Kerr 8 outcome mismatches and
        # 456 rays handed back, toy 14 mismatches. Toy checks outcomes only: its
        # step grids drift apart at the shell joins, so values may differ by up
        # to one bisection cell (docs/GPU_TRACER.md).
        add_test(NAME gpu_trace_loose_events_kerr COMMAND gravastar_gpu_trace --compare-cpu --check
            --summary --config benchmarks/optics_keplerian_kerr_stars_v1.json --resolution-scale 2
            --event-tolerance 1e-2 --output results/local/gpu_trace_loose_kerr_ctest.json)
        add_test(NAME gpu_trace_loose_events_toy COMMAND gravastar_gpu_trace --compare-cpu
            --check-outcomes --summary --config benchmarks/optics_keplerian_stars_v1.json
            --resolution-scale 2 --event-tolerance 1e-2
            --output results/local/gpu_trace_loose_toy_ctest.json)
        set_tests_properties(gpu_trace_vs_cpu gpu_trace_vs_cpu_kerr gpu_trace_loose_events_kerr
            gpu_trace_loose_events_toy PROPERTIES TIMEOUT 300 LABELS desktop)
        add_test(NAME gpu_precision COMMAND gravastar_gpu_precision --check
            --width 32 --height 24 --output results/local/gpu_precision_ctest.json)
        set_tests_properties(gpu_precision PROPERTIES TIMEOUT 300 LABELS desktop)
        # FP32 with careful FP64 edges against full FP64 (docs/EDGE_STUDY.md).
        add_executable(gravastar_careful_tests tests/careful_tests.cpp)
        target_link_libraries(gravastar_careful_tests PRIVATE gravastar_careful_looks)
        target_compile_definitions(gravastar_careful_tests PRIVATE
            GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
            GRAVASTAR_TRACE64_SPV="${GRAVASTAR_TRACE64_SPV}"
            GRAVASTAR_TRACE32_SPV="${GRAVASTAR_TRACE32_SPV}")
        add_dependencies(gravastar_careful_tests gravastar_trace_shader)
        add_test(NAME careful_edges COMMAND gravastar_careful_tests)
        set_tests_properties(careful_edges PROPERTIES TIMEOUT 300 LABELS desktop)
        # The studio's render worker without a window: pictures during a drag.
        add_executable(gravastar_studio_render_tests tests/studio_render_tests.cpp
            tools/studio_render.cpp)
        target_link_libraries(gravastar_studio_render_tests PRIVATE gravastar_stills)
        target_compile_definitions(gravastar_studio_render_tests PRIVATE
            GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
            GRAVASTAR_TRACE64_SPV="${GRAVASTAR_TRACE64_SPV}"
            GRAVASTAR_TRACE32_SPV="${GRAVASTAR_TRACE32_SPV}")
        add_dependencies(gravastar_studio_render_tests gravastar_trace_shader)
        add_test(NAME studio_render_drag COMMAND gravastar_studio_render_tests)
        set_tests_properties(studio_render_drag PROPERTIES TIMEOUT 300 LABELS desktop)
        # Thick gas: GPU sum against its CPU twin, and no change to light paths.
        add_executable(gravastar_gas_tests tests/gas_tests.cpp)
        target_link_libraries(gravastar_gas_tests PRIVATE gravastar_gpu_optics gravastar_looks)
        target_compile_definitions(gravastar_gas_tests PRIVATE
            GRAVASTAR_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
            GRAVASTAR_TRACE64_SPV="${GRAVASTAR_TRACE64_SPV}")
        add_dependencies(gravastar_gas_tests gravastar_trace_shader)
        add_test(NAME gas_gpu_vs_cpu COMMAND gravastar_gas_tests)
        set_tests_properties(gas_gpu_vs_cpu PROPERTIES TIMEOUT 300 LABELS desktop)
        # A small picture from the command line; its folder must be empty first.
        set(GRAVASTAR_STILL_SMOKE "${CMAKE_CURRENT_BINARY_DIR}/still-smoke")
        add_test(NAME still_tool_clean COMMAND "${CMAKE_COMMAND}" -E rm -rf "${GRAVASTAR_STILL_SMOKE}")
        add_test(NAME still_tool COMMAND gravastar_still --out "${GRAVASTAR_STILL_SMOKE}/low.png"
            --size 160x90 --rays 2 --maths fast --shot low --effects cinematic)
        # A name that can't be saved is refused before anything is traced.
        add_test(NAME still_tool_bad_name COMMAND gravastar_still --out results/local/picture.jpg)
        set_tests_properties(still_tool_bad_name PROPERTIES WILL_FAIL TRUE TIMEOUT 5 LABELS desktop)
        set_tests_properties(still_tool_clean PROPERTIES FIXTURES_SETUP still_clean LABELS desktop)
        set_tests_properties(still_tool PROPERTIES FIXTURES_REQUIRED still_clean LABELS desktop)
        # Needs a Wayland or X11 session.
        add_test(NAME vulkan_studio_smoke COMMAND gravastar_studio --smoke)
        # Real render path: quality change, long-job cancel, resize, minimize,
        # camera change, finished-image screenshot (Phase E step 5).
        add_test(NAME vulkan_studio_render_smoke COMMAND gravastar_studio --render-smoke)
        add_test(NAME vulkan_studio_render_smoke_fast COMMAND gravastar_studio --render-smoke --maths fast)
        add_test(NAME vulkan_studio_render_smoke_look COMMAND gravastar_studio --render-smoke
            --maths fast --look gold)
        set_tests_properties(vulkan_studio_render_smoke vulkan_studio_render_smoke_fast
            vulkan_studio_render_smoke_look PROPERTIES TIMEOUT 300)
        set_tests_properties(vulkan_device_audit vulkan_studio_smoke vulkan_studio_render_smoke
            vulkan_studio_render_smoke_fast vulkan_studio_render_smoke_look
            vulkan_metric_fp32 vulkan_ray_fp32 PROPERTIES LABELS desktop)
        if(GRAVASTAR_SANITIZERS)
            # Measured 2026-11-23: every LeakSanitizer report in these tests is
            # allocated inside the run-time-loaded GPU driver or libdbus, not in
            # project code. Address and undefined-behavior checks stay on.
            set_tests_properties(vulkan_device_audit vulkan_studio_smoke vulkan_studio_render_smoke
                vulkan_studio_render_smoke_fast vulkan_studio_render_smoke_look vulkan_metric_fp32 vulkan_ray_fp32 gpu_precision gpu_trace_vs_cpu gpu_trace_vs_cpu_kerr
                gpu_trace_loose_events_kerr gpu_trace_loose_events_toy studio_render_drag still_tool gas_gpu_vs_cpu careful_edges
                # Same driver/libdbus allocations (checked 2026-11-25 on part1).
                recording_gpu_part1 recording_gpu_part2 recording_gpu_verify
                PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
        endif()
    endif()
endif()

# --- Standalone quad-precision reference suites (from backup/astra-work) ---
# Each carries its own copy of the toy metric and does not call production
# geometry or optics code, so these are independent references, not tests of
# the tracer. They need the GCC/Clang __float128 extension and libquadmath.
if(BUILD_TESTING)
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_LIBRARIES quadmath)
    check_cxx_source_compiles("
        #include <quadmath.h>
        int main() { __float128 x = 2; return sqrtq(x) > 1 ? 0 : 1; }"
        GRAVASTAR_HAVE_QUADMATH)
    unset(CMAKE_REQUIRED_LIBRARIES)
    if(GRAVASTAR_HAVE_QUADMATH)
        add_executable(gravastar_geodesic_reference tests/geodesic_cross_validation.cpp)
        target_include_directories(gravastar_geodesic_reference PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include)
        target_compile_features(gravastar_geodesic_reference PRIVATE cxx_std_20)
        target_link_libraries(gravastar_geodesic_reference PRIVATE quadmath)
        add_test(NAME standalone_geodesic_reference COMMAND gravastar_geodesic_reference)

        add_executable(gravastar_zamo_shadow_reference tests/zamo_shadow_validation.cpp)
        target_compile_features(gravastar_zamo_shadow_reference PRIVATE cxx_std_20)
        target_link_libraries(gravastar_zamo_shadow_reference PRIVATE quadmath)
        add_test(NAME standalone_zamo_shadow_reference COMMAND gravastar_zamo_shadow_reference)

        set_tests_properties(standalone_geodesic_reference standalone_zamo_shadow_reference
            PROPERTIES LABELS standalone-reference TIMEOUT 300)
    else()
        message(STATUS "libquadmath not available: standalone quad references skipped")
    endif()
endif()

if(BUILD_TESTING)
    add_executable(gravastar_image_io_tests tests/image_io_tests.cpp)
    target_link_libraries(gravastar_image_io_tests PRIVATE gravastar_recording)
    add_test(NAME recording_image_io COMMAND gravastar_image_io_tests)
    set_tests_properties(recording_image_io PROPERTIES TIMEOUT 60 LABELS recording)
endif()

# --- Recording lifecycle test (needs external ffmpeg and ffprobe) ---
if(BUILD_TESTING)
    find_program(FFMPEG_EXECUTABLE ffmpeg)
    find_program(FFPROBE_EXECUTABLE ffprobe)
    if(FFMPEG_EXECUTABLE AND FFPROBE_EXECUTABLE)
        add_executable(gravastar_recording_test tests/deterministic_recording_test.cpp)
        target_link_libraries(gravastar_recording_test PRIVATE gravastar_recording)
        add_test(NAME recording_lifecycle COMMAND gravastar_recording_test)
        add_executable(gravastar_recording_fault_tests tests/recording_fault_tests.cpp)
        target_link_libraries(gravastar_recording_fault_tests PRIVATE gravastar_recording)
        add_test(NAME recording_fault_injection COMMAND gravastar_recording_fault_tests)
        set_tests_properties(recording_fault_injection PROPERTIES TIMEOUT 300 LABELS recording)
        set_tests_properties(recording_lifecycle PROPERTIES LABELS recording)
    else()
        message(STATUS "ffmpeg/ffprobe not found: recording lifecycle test skipped")
    endif()
endif()

# Optional GPL GYOTO reference; needs gravastar_optics, so it comes last.
if(GRAVASTAR_GYOTO_REFERENCE)
    add_subdirectory(reference/gyoto)
endif()
