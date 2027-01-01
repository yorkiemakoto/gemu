cmake_minimum_required(VERSION 3.20)
project(gemu VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Accept legacy options from existing build directories and command lines.
# Keep the fallback out of the cache so later edits to the old option still work.
function(gemu_setting key type default_value description)
    if(DEFINED GPUEMU_${key} AND NOT DEFINED GEMU_${key})
        set(GEMU_${key} "${GPUEMU_${key}}" PARENT_SCOPE)
    else()
        set(GEMU_${key} "${default_value}" CACHE ${type} "${description}")
    endif()
endfunction()

gemu_setting(SANITIZE BOOL OFF "Enable AddressSanitizer and UndefinedBehaviorSanitizer")
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    add_compile_options(-Wall -Wextra -Wpedantic -Wconversion -Wshadow)
    if(GEMU_SANITIZE)
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer
                            -fno-sanitize-recover=all)
        add_link_options(-fsanitize=address,undefined)
    endif()
elseif(GEMU_SANITIZE)
    message(FATAL_ERROR "GEMU_SANITIZE requires Clang or GCC")
endif()

# Build both spellings from the same objects. Each name remains a real build
# target and a standalone artifact for clients linking outside CMake.
add_library(gemu_objects OBJECT src/gemu.cpp src/api.cpp src/memory.cpp src/v1.cpp src/interpreter.cpp
            src/compute/backend.cpp src/compute/ptx.cpp
            src/compute/amd_image.cpp src/compute/amd_decode.cpp src/compute/amd.cpp
            src/v3d/device.cpp src/v3d/trace.cpp src/v3d/decode.cpp src/v3d/execute.cpp src/v3d/image.cpp
            src/v3d/profile.cpp src/v3d/mmio.cpp src/v3d/mmu.cpp src/v3d/timing.cpp)
target_include_directories(gemu_objects PRIVATE src include)
add_library(gemu_cli_objects OBJECT cli/main.cpp cli/compute.cpp cli/v3d.cpp cli/replay.cpp cli/timing.cpp)
target_include_directories(gemu_cli_objects PRIVATE include)

foreach(name IN ITEMS gemu gpuemu)
    add_library(${name}_lib STATIC $<TARGET_OBJECTS:gemu_objects>)
    set_target_properties(${name}_lib PROPERTIES OUTPUT_NAME ${name})
    target_include_directories(${name}_lib PUBLIC include)

    add_executable(${name} $<TARGET_OBJECTS:gemu_cli_objects>)
    target_link_libraries(${name} PRIVATE ${name}_lib)
endforeach()
add_library(gemu::gemu ALIAS gemu_lib)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

set(GEMU_KUDA_SDK "" CACHE PATH "Optional KUDA sources from ports/kuda/stage.sh")
if(GEMU_KUDA_SDK)
    add_subdirectory(ports/kuda)
endif()
