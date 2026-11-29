add_library(v8_base STATIC
    src/decimal.cpp
    src/diagnostic.cpp
    src/guid.cpp
    src/string_utils.cpp
    src/version.cpp)

add_library(v8::base ALIAS v8_base)

target_include_directories(v8_base PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

target_compile_definitions(v8_base PUBLIC
    V8TOOLKIT_VERSION_STRING="${PROJECT_VERSION}")
