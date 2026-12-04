cmake_minimum_required(VERSION 3.16)
project(g32s10x_lab LANGUAGES C)

include(CTest)
if(BUILD_TESTING)
    set(theme_dir apps/usb_display/ui/themes/handheld_rt)
    add_executable(handheld_rt_tests
        tests/test_handheld_rt.c
        ${theme_dir}/rt_core.c
        ${theme_dir}/rt_scene.c
    )
    target_include_directories(handheld_rt_tests PRIVATE apps/usb_display)
    set_target_properties(handheld_rt_tests PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED YES
        C_EXTENSIONS NO
    )
    if(MSVC)
        target_compile_options(handheld_rt_tests PRIVATE /UNDEBUG)
    else()
        target_compile_options(handheld_rt_tests PRIVATE -UNDEBUG)
        target_link_libraries(handheld_rt_tests PRIVATE m)
    endif()
    add_test(NAME handheld_rt COMMAND handheld_rt_tests)
endif()
