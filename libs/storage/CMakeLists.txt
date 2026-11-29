add_library(v8_storage STATIC
    src/bytes.cpp
    src/container.cpp
    src/database.cpp
    src/inflate.cpp
    src/object_reader.cpp
    src/page_file.cpp
    src/table.cpp
    src/text_format.cpp
    src/value.cpp)

add_library(v8::storage ALIAS v8_storage)

target_include_directories(v8_storage PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

target_link_libraries(v8_storage PUBLIC v8::base)
