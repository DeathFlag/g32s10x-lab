cmake_minimum_required(VERSION 3.16)
project(g32s10x_lab LANGUAGES C)

include(CTest)
if(BUILD_TESTING)
    function(add_lab_test name)
        add_executable(${name} ${ARGN})
        set_target_properties(${name} PROPERTIES
            C_STANDARD 11
            C_STANDARD_REQUIRED YES
            C_EXTENSIONS NO
        )
        if(MSVC)
            target_compile_options(${name} PRIVATE /UNDEBUG)
        else()
            target_compile_options(${name} PRIVATE -UNDEBUG)
            target_link_libraries(${name} PRIVATE m)
        endif()
        add_test(NAME ${name} COMMAND ${name})
    endfunction()

    set(rt apps/usb_display/ui/themes/handheld_rt)
    add_lab_test(handheld_rt
        tests/test_handheld_rt.c ${rt}/rt_core.c ${rt}/rt_scene.c)
    target_include_directories(handheld_rt PRIVATE apps/usb_display)

    add_lab_test(graphics565 libs/graphics/tests/host.c
        libs/graphics/graphics565.c libs/image_accel/image_accel_reference.c)
    target_include_directories(graphics565 PRIVATE
        libs/graphics/include libs/image_accel/include)

    add_lab_test(graphics565_damage libs/graphics/tests/damage_host.c
        libs/graphics/graphics565_damage.c)
    target_include_directories(graphics565_damage PRIVATE libs/graphics/include)

    add_lab_test(graphics3d libs/graphics3d/tests/host.c libs/graphics3d/graphics3d.c)
    target_include_directories(graphics3d PRIVATE libs/graphics3d/include)

    add_lab_test(graphics3d_indexed libs/graphics3d/tests/indexed.c libs/graphics3d/graphics3d.c)
    target_include_directories(graphics3d_indexed PRIVATE libs/graphics3d/include)

    add_lab_test(mountain_rays apps/mountain/tests/ray_kernel_test.c
        apps/mountain/mountain_ray_kernel.c)
    target_include_directories(mountain_rays PRIVATE apps/mountain)

    set(npd apps/neon_pinball_dungeon/src)
    add_lab_test(npd_physics
        ${npd}/tests/test_npd_physics.c ${npd}/npd_sim.c ${npd}/npd_math.c)
    target_include_directories(npd_physics PRIVATE ${npd})

    add_lab_test(npd_game
        ${npd}/tests/test_npd_game.c
        ${npd}/npd_math.c ${npd}/npd_sim.c ${npd}/npd_render.c
        ${npd}/npd_scene_table.c ${npd}/npd_scene_actors.c ${npd}/npd_scene_fx.c
        ${npd}/npd_text.c ${npd}/npd_ui.c ${npd}/npd_ui_pages.c
        ${npd}/npd_game.c ${npd}/npd_font.c ${npd}/npd_table_art.c)
    target_include_directories(npd_game PRIVATE ${npd})
endif()

if(BUILD_TESTING)
    set(cpr apps/coin_push_rpg/src)
    add_lab_test(cpr_physics
        ${cpr}/tests/test_cpr_physics.c ${cpr}/cpr_pusher.c ${cpr}/cpr_math.c)
    target_include_directories(cpr_physics PRIVATE ${cpr})

    add_lab_test(cpr_game
        ${cpr}/tests/test_cpr_game.c
        ${cpr}/cpr_math.c ${cpr}/cpr_pusher.c ${cpr}/cpr_game.c
        ${cpr}/cpr_rpg.c ${cpr}/cpr_save.c ${cpr}/cpr_draw.c
        libs/graphics3d/graphics3d.c ${cpr}/cpr_scene.c ${cpr}/cpr_stage.c ${cpr}/cpr_machine.c ${cpr}/cpr_ui.c ${cpr}/cpr_font.c)
    target_include_directories(cpr_game PRIVATE ${cpr} libs/graphics3d/include)
endif()
