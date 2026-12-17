cmake_minimum_required(VERSION 3.22.1)
project(faceship_probe LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_program(GLSLANG_VALIDATOR glslangValidator REQUIRED)

set(SHADER_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders)
set(SHADER_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${SHADER_OUT_DIR})

set(SHADER_FILES
    background.vert
    background.frag
    scene.vert
    scene.frag
    composite.vert
    composite.frag
)

set(SPV_FILES "")
foreach(shader ${SHADER_FILES})
    set(src "${SHADER_SRC_DIR}/${shader}")
    set(spv "${SHADER_OUT_DIR}/${shader}.spv")
    add_custom_command(
        OUTPUT "${spv}"
        COMMAND "${GLSLANG_VALIDATOR}" -V --target-env vulkan1.1 -o "${spv}" "${src}"
        DEPENDS "${src}"
        COMMENT "Compiling shader ${shader}"
        VERBATIM
    )
    list(APPEND SPV_FILES "${spv}")
endforeach()

set(GENERATED_HEADER "${SHADER_OUT_DIR}/shaders_generated.h")
add_custom_command(
    OUTPUT "${GENERATED_HEADER}"
    COMMAND python3 "${SHADER_SRC_DIR}/embed_spirv.py" "${SHADER_OUT_DIR}" "${GENERATED_HEADER}"
    DEPENDS ${SPV_FILES} "${SHADER_SRC_DIR}/embed_spirv.py"
    COMMENT "Embedding SPIR-V shaders"
    VERBATIM
)

add_custom_target(faceship_shaders DEPENDS "${GENERATED_HEADER}")

add_library(faceship_probe SHARED
    native.cpp
    renderer.cpp
    scene.cpp
    math.h
    scene.h
)

add_dependencies(faceship_probe faceship_shaders)
target_compile_definitions(faceship_probe PRIVATE VK_USE_PLATFORM_ANDROID_KHR=1)
target_include_directories(faceship_probe PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${SHADER_OUT_DIR}
)
target_compile_options(faceship_probe PRIVATE
    -O2
    -Wall
    -Wextra
    -Wno-unused-parameter
    -fexceptions
)
target_link_libraries(faceship_probe
    android
    log
    vulkan
)
