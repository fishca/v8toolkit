add_library(v8_formdesign STATIC
    src/form_document.cpp)

add_library(v8::formdesign ALIAS v8_formdesign)

target_include_directories(v8_formdesign PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

target_link_libraries(v8_formdesign PUBLIC v8::base v8::form)
