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
    src/document_area.cpp
    src/document_area.h
    src/bsl_highlighter.cpp
    src/bsl_highlighter.h
    src/bsl_folding.cpp
    src/bsl_folding.h
    src/bsl_editor.cpp
    src/bsl_editor.h
    src/catalog_create.cpp
    src/catalog_create.h
    src/catalog_attribute_dialog.cpp
    src/common_module_dialog.cpp
    src/form_field_dialog.cpp
    src/form_group_dialog.cpp
    src/form_button_dialog.cpp
    src/form_create_dialog.cpp
    src/session_parameter_dialog.cpp
    src/common_attribute_dialog.cpp
    src/exchange_plan_dialog.cpp
    src/filter_criterion_dialog.cpp
    src/filter_criterion_dialog.h
    src/event_subscription_dialog.cpp
    src/event_subscription_dialog.h
    src/journal_column_dialog.cpp
    src/journal_column_dialog.h
    src/scheduled_job_dialog.cpp
    src/scheduled_job_dialog.h
    src/object_dialog.cpp
    src/object_dialog.h
    src/information_register_dialog.cpp
    src/information_register_dialog.h
    src/accumulation_register_dialog.cpp
    src/accumulation_register_dialog.h
    src/accounting_register_dialog.cpp
    src/accounting_register_dialog.h
    src/catalog_edit.cpp
    src/catalog_edit.h
    src/catalog_edit_dialog.cpp
    src/catalog_edit_dialog.h
    src/cf_catalog.cpp
    src/cf_catalog.h
    src/common_module_dialog.h
    src/form_field_dialog.h
    src/form_group_dialog.h
    src/form_button_dialog.h
    src/form_create_dialog.h
    src/session_parameter_dialog.h
    src/common_attribute_dialog.h
    src/exchange_plan_dialog.h
    src/metadata_icons.cpp
    src/metadata_icons.h
    src/form_view.cpp
    src/form_view.h
    src/mxl_view.cpp
    src/mxl_view.h
    src/object_palette.cpp
    src/object_palette.h
    src/object_inspector.cpp
    src/object_inspector.h
    src/shell/fluent.cpp
    src/shell/fluent.h
    src/shell/metadata_tree.cpp
    src/shell/metadata_tree.h
    src/formui/form_style.h
    src/formui/form_theme.cpp
    src/formui/form_theme.h
    src/formui/form_icons.cpp
    src/formui/form_icons.h
    src/formui/form_fields.cpp
    src/formui/form_fields.h
    src/formui/form_buttons.cpp
    src/formui/form_buttons.h
    src/formui/form_containers.cpp
    src/formui/form_containers.h
    src/formui/form_indicators.cpp
    src/formui/form_indicators.h
    src/formui/form_table.cpp
    src/formui/form_table.h
    src/formui/gallery.cpp
    src/formui/gallery.h
    src/formdesign/form_document_json.cpp
    src/formdesign/form_document_json.h
    src/formdesign/form_design_common.h
    src/formdesign/form_designer.cpp
    src/formdesign/form_designer.h
    src/formdesign/element_palette.cpp
    src/formdesign/element_palette.h
    src/formdesign/element_tree.cpp
    src/formdesign/element_tree.h
    src/formdesign/form_canvas.cpp
    src/formdesign/form_canvas.h
    src/formdesign/form_inspector.cpp
    src/formdesign/form_inspector.h)

qt_add_resources(v8designer "designer_icons"
    PREFIX "/icons"
    FILES ${V8_DESIGNER_ICON_FILES})

target_include_directories(v8designer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_link_libraries(v8designer PRIVATE Qt6::Widgets v8::bsl v8::metadata v8::form
    v8::formdesign v8::mxl)

if(WIN32)
    # Тёмная шапка окна Windows 11: DwmSetWindowAttribute.
    target_link_libraries(v8designer PRIVATE dwmapi)
endif()


if(V8_BUILD_TESTS)
    add_subdirectory(tests)
endif()

set_target_properties(v8designer PROPERTIES
    WIN32_EXECUTABLE ON)
