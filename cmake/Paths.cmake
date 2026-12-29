# Normalize __FILE__ in Release assertions and logging. Applies to SDK libraries too.
# Preserve relative assertion strings used by the 792 MHz game packages.
if(LAB_APP MATCHES "^(coin_push_rpg|neon_pinball_dungeon)$")
    set(lab_source_prefix "${CMAKE_SOURCE_DIR}/=")
else()
    set(lab_source_prefix "${CMAKE_SOURCE_DIR}=SDK")
endif()
add_compile_options("-ffile-prefix-map=${lab_source_prefix}"
                    "-ffile-prefix-map=${CMAKE_BINARY_DIR}=BUILD"
                    "-ffile-prefix-map=${LAB_TREE}/apps=SDK/app"
                    "-ffile-prefix-map=${LAB_TREE}/libs=SDK/code/middleware"
                    "-ffile-prefix-map=${LAB_TREE}/benchmarks=SDK/test/g32s10/module")
if(LAB_ASSETS)
    add_compile_options("-ffile-prefix-map=${LAB_ASSETS}=SDK/app")
endif()
