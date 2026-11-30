qt_standard_project_setup()

file(GLOB V8_DESIGNER_ICON_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/metadata/*.png"
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/app/*.png")

# qt_add_resources требует относительный путь либо явный alias. Файлы лежат
# в двух каталогах, поэтому задаём alias по имени файла: :/icons/<name>.png.
foreach(icon_file IN LISTS V8_DESIGNER_ICON_FILES)
    get_filename_component(icon_name "${icon_file}" NAME)
    set_source_files_properties("${icon_file}" PROPERTIES QT_RESOURCE_ALIAS "${icon_name}")
endforeach()

qt_add_executable(v8designer
    src/main.cpp
    src/main_window.cpp
    src/main_window.h
    src/bsl_highlighter.cpp
    src/bsl_highlighter.h
    src/cf_catalog.cpp
    src/cf_catalog.h
    src/metadata_icons.cpp
    src/metadata_icons.h
    src/form_view.cpp
    src/form_view.h
    src/mxl_view.cpp
    src/mxl_view.h
    src/object_palette.cpp
    src/object_palette.h)

qt_add_resources(v8designer "designer_icons"
    PREFIX "/icons"
    FILES ${V8_DESIGNER_ICON_FILES})

target_link_libraries(v8designer PRIVATE Qt6::Widgets v8::bsl v8::metadata v8::form v8::mxl)

target_compile_definitions(v8designer PRIVATE
    V8_EXAMPLE_DIR="${CMAKE_SOURCE_DIR}/examples")

set_target_properties(v8designer PROPERTIES
    WIN32_EXECUTABLE ON)
