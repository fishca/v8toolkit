add_library(v8_form STATIC
    src/form.cpp
    src/form_fonts.cpp
    src/form_platform_columns.cpp
    src/form_styles.cpp
    src/form_types.cpp
    src/form_xml.cpp
    src/object_xml.cpp
    src/form_xml_writer.cpp
    src/form_dump_create.cpp)

add_library(v8::form ALIAS v8_form)

target_include_directories(v8_form PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

target_link_libraries(v8_form PUBLIC v8::base v8::metadata v8::xml)
