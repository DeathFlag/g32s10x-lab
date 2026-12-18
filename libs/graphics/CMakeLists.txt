# Header-only CPU/AIE operations. No framebuffer, V0 or image_accel dependency.
function(graphics565_pixels_link target)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include")
endfunction()

function(graphics565_link target)
    target_sources(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/graphics565.c")
    graphics565_pixels_link(${target})
endfunction()

function(graphics565_damage_link target)
    target_sources(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/graphics565_damage.c")
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include")
endfunction()

function(graphics565_swapchain_link target)
    if(NOT CONFIG_MIDDLEWARE_FB OR NOT CONFIG_DRIVER_DPU)
        message(FATAL_ERROR "graphics565_swapchain requires the G32S10 framebuffer and DPU")
    endif()
    graphics565_damage_link(${target})
    target_sources(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/graphics565_swapchain.c")
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include")
endfunction()
