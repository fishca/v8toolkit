cmake_minimum_required(VERSION 3.25)

project(v8toolkit
    VERSION 0.44.0
    DESCRIPTION "Open-source core of a 1C:Enterprise-like platform"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(V8_BUILD_UI "Build Qt-based applications" ON)
option(V8_USE_QLEMENTINE "Build the Qt configurator with the Qlementine style" ON)
option(V8_BUILD_TESTS "Build tests" ON)
option(V8_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

if(MSVC)
    add_compile_options(/utf-8 /W4 /permissive- /Zc:__cplusplus /EHsc)
    if(V8_WARNINGS_AS_ERRORS)
        add_compile_options(/WX)
    endif()
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
    if(V8_WARNINGS_AS_ERRORS)
        add_compile_options(-Werror)
    endif()
endif()

add_subdirectory(libs/base)
add_subdirectory(libs/xml)
add_subdirectory(libs/storage)
add_subdirectory(libs/bsl)
add_subdirectory(libs/metadata)
add_subdirectory(libs/form)
add_subdirectory(libs/formdesign)
add_subdirectory(libs/mxl)
add_subdirectory(apps/cli)

if(V8_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
    add_subdirectory(apps/cli/tests)
endif()

if(V8_BUILD_UI)
    find_package(Qt6 6.5 COMPONENTS Widgets QUIET)
    if(Qt6_FOUND)
        add_subdirectory(apps/designer)
    else()
        message(WARNING
            "Qt6 Widgets not found: v8designer will not be built. "
            "Configure with -DCMAKE_PREFIX_PATH=<Qt installation> or -DV8_BUILD_UI=OFF.")
    endif()
endif()

