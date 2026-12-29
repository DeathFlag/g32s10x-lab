cmake_minimum_required(VERSION 3.16)
project(lab_examples LANGUAGES C)
enable_testing()
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(host_dir "${CMAKE_CURRENT_SOURCE_DIR}/host")
set(libs "${CMAKE_CURRENT_SOURCE_DIR}/../libs")
include("${libs}/graphics/CMakeLists.txt")

# Single-threaded CPU reference plus the optional task-level extension.
function(host_router target)
    target_sources(${target} PRIVATE "${libs}/graphics/gfx_device.c"
        "${libs}/image_accel/image_accel.c" "${libs}/image_accel/image_accel_reference.c")
    target_include_directories(${target} PRIVATE "${libs}/graphics/include"
        "${libs}/image_accel/include" "${host_dir}")
endfunction()

foreach(example minimal_app minimal_board_port minimal_accel_backend pixels_only)
    add_subdirectory(${example})
    add_test(NAME ${example} COMMAND ${example})
endforeach()
add_executable(gfx_ops_v2 ../benchmarks/graphics_ops/gfx_ops_v2.c)
host_router(gfx_ops_v2)
add_test(NAME gfx_ops_v2 COMMAND gfx_ops_v2)
