add_library(v8_xml STATIC
    src/document.cpp
    src/node.cpp
    src/parser.cpp)

add_library(v8::xml ALIAS v8_xml)

target_include_directories(v8_xml PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

target_link_libraries(v8_xml PUBLIC v8::base)
