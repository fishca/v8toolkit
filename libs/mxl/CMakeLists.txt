add_library(v8_mxl STATIC
    src/mxl_document.cpp
    src/mxl_edit.cpp
    src/mxl_reader.cpp
    src/mxl_validate.cpp
    src/mxl_writer.cpp)

add_library(v8::mxl ALIAS v8_mxl)

target_include_directories(v8_mxl PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

target_link_libraries(v8_mxl PUBLIC v8::base v8::metadata)
