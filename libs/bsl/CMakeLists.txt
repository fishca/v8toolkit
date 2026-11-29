add_library(v8_bsl STATIC
    src/interpreter.cpp
    src/lexer.cpp
    src/parser.cpp
    src/value.cpp)

add_library(v8::bsl ALIAS v8_bsl)

target_include_directories(v8_bsl PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

target_link_libraries(v8_bsl PUBLIC v8::base)
