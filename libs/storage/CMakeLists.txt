add_library(v8_storage STATIC
    src/bytes.cpp
    src/container.cpp
    src/container_writer.cpp
    src/database.cpp
    src/database_create.cpp
    src/database_writer.cpp
    src/deflate.cpp
    src/empty_base_content.cpp
    src/free_page_space.cpp
    src/free_pages.cpp
    src/index_builder.cpp
    src/index_key.cpp
    src/index_reader.cpp
    src/inflate.cpp
    src/object_reader.cpp
    src/object_writer.cpp
    src/page_file.cpp
    src/page_store.cpp
    src/repacker.cpp
    src/table.cpp
    src/text_format.cpp
    src/value.cpp
    src/zip.cpp)

add_library(v8::storage ALIAS v8_storage)

target_include_directories(v8_storage PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

target_link_libraries(v8_storage PUBLIC v8::base)
