cmake_minimum_required(VERSION 3.20)
project(gpuemu VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(GPUEMU_SANITIZE "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    add_compile_options(-Wall -Wextra -Wpedantic -Wconversion -Wshadow)
    if(GPUEMU_SANITIZE)
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer
                            -fno-sanitize-recover=all)
        add_link_options(-fsanitize=address,undefined)
    endif()
elseif(GPUEMU_SANITIZE)
    message(FATAL_ERROR "GPUEMU_SANITIZE requires Clang or GCC")
endif()

add_library(gpuemu_lib STATIC src/api.cpp src/memory.cpp src/v1.cpp src/interpreter.cpp
            src/v3d/decode.cpp src/v3d/execute.cpp src/v3d/image.cpp)
target_include_directories(gpuemu_lib PRIVATE src)
set_target_properties(gpuemu_lib PROPERTIES OUTPUT_NAME gpuemu)
target_include_directories(gpuemu_lib PUBLIC include)

add_executable(gpuemu cli/main.cpp cli/v3d.cpp)
target_link_libraries(gpuemu PRIVATE gpuemu_lib)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
