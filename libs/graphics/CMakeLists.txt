# Capture the include directory for CMake 3.16 portable builds.
set(_LAB_GFX_DIR "${CMAKE_CURRENT_LIST_DIR}")

# Header-only CPU/AIE operations. No framebuffer, V0 or image_accel dependency.
function(graphics565_pixels_link target)
    target_include_directories(${target} PRIVATE "${_LAB_GFX_DIR}/include")
endfunction()

function(graphics565_link target)
    target_sources(${target} PRIVATE "${_LAB_GFX_DIR}/graphics565.c"
        "${_LAB_GFX_DIR}/gfx_device.c")
    graphics565_pixels_link(${target})
endfunction()

function(graphics565_damage_link target)
    target_sources(${target} PRIVATE "${_LAB_GFX_DIR}/graphics565_damage.c")
    target_include_directories(${target} PRIVATE "${_LAB_GFX_DIR}/include")
endfunction()

# The embedding target supplies gfx_display_ops_t and owns its display port.
function(gfx_swapchain_core_link target)
    graphics565_damage_link(${target})
    target_sources(${target} PRIVATE "${_LAB_GFX_DIR}/graphics565_swapchain.c")
endfunction()

function(graphics565_swapchain_link target)
    if(NOT CONFIG_MIDDLEWARE_FB OR NOT CONFIG_DRIVER_DPU)
        message(FATAL_ERROR "graphics565_swapchain requires the G32S10 framebuffer and DPU")
    endif()
    gfx_swapchain_core_link(${target})
    target_sources(${target} PRIVATE "${LAB_PANEL_DIR}/display.c")
endfunction()
