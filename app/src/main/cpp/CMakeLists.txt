cmake_minimum_required(VERSION 3.22.1)
project(faceship_probe LANGUAGES C CXX)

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

# ---------------------------------------------------------------- third party
set(BLOODFRAME_DIR ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/bloodframe)
set(VOLK_DIR ${BLOODFRAME_DIR}/thirdparty/volk)
set(ADRENOTOOLS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/adrenotools)
set(LINKERNSBYPASS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/linkernsbypass)

if(NOT EXISTS ${VOLK_DIR}/volk.c)
    message(FATAL_ERROR "thirdparty/bloodframe submodules are missing (volk): run git submodule update --init --recursive")
endif()

# One copy of volk for the probe. libbloodframe.so is built separately with its own hidden copy.
add_library(app_volk STATIC ${VOLK_DIR}/volk.c)
target_include_directories(app_volk PUBLIC ${VOLK_DIR})
target_compile_definitions(app_volk PUBLIC VK_NO_PROTOTYPES VK_USE_PLATFORM_ANDROID_KHR=1)

add_library(linkernsbypass STATIC
    ${LINKERNSBYPASS_DIR}/android_linker_ns.cpp
    ${LINKERNSBYPASS_DIR}/elf_soname_patcher.cpp
)
target_include_directories(linkernsbypass PUBLIC ${LINKERNSBYPASS_DIR})
target_compile_options(linkernsbypass PRIVATE -w)

add_library(adrenotools STATIC ${ADRENOTOOLS_DIR}/driver.cpp)
target_include_directories(adrenotools PUBLIC
    ${ADRENOTOOLS_DIR}/include
    ${ADRENOTOOLS_DIR}
    ${LINKERNSBYPASS_DIR}
)
target_compile_options(adrenotools PRIVATE -w)
target_link_libraries(adrenotools PUBLIC linkernsbypass dl log)

# The two adrenotools hook libraries are built by CI directly with clang++ and copied into
# app/src/main/jniLibs/arm64-v8a so they link libc++ statically (see .github/workflows/build-apk.yml).

# ---------------------------------------------------------------- probe
add_library(faceship_probe SHARED
    native.cpp
    renderer.cpp
    scene.cpp
    frame_gen.cpp
    vk_loader.cpp
    fs_math.h
    scene.h
    frame_gen.h
    vk_loader.h
)

add_dependencies(faceship_probe faceship_shaders)
target_compile_definitions(faceship_probe PRIVATE VK_USE_PLATFORM_ANDROID_KHR=1)
target_link_options(faceship_probe PRIVATE -Wl,-z,max-page-size=16384)
target_include_directories(faceship_probe PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${SHADER_OUT_DIR}
    ${BLOODFRAME_DIR}/android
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
    nativewindow
    dl
    app_volk
    adrenotools
)
