add_executable(v8_designer_tests
    main.cpp
    test_build_info.cpp
    test_catalog_create.cpp
    test_database_create.cpp
    test_form_document_json.cpp
    test_bsl_folding.cpp
    test_bsl_editor.cpp
    ../src/bsl_editor.cpp
    ../src/bsl_folding.cpp
    ../src/bsl_highlighter.cpp
    ../src/formui/form_theme.cpp
    ../src/catalog_create.cpp
    ../src/scheduled_job_dialog.cpp
    ../src/scheduled_job_dialog.h
    ../src/object_dialog.cpp
    ../src/object_dialog.h
    ../src/accumulation_register_dialog.cpp
    ../src/accumulation_register_dialog.h
    ../src/shell/build_info.cpp
    ../src/shell/theme.cpp
    ../src/shell/chrome.cpp
    ../src/metadata_icons.cpp
    ../src/formdesign/form_document_json.cpp
    ../src/formdesign/element_palette.cpp
    ../src/formdesign/element_tree.cpp
    ../src/formdesign/form_canvas.cpp
    ../src/formdesign/form_inspector.cpp
    ../src/formdesign/form_designer.cpp
    test_scheduled_job_dialog.cpp
    test_object_dialog.cpp
    test_external_ui.cpp
    test_object_inspector.cpp
    ../src/catalog_attribute_dialog.cpp
    ../src/catalog_attribute_dialog.h
    ../src/external_object_dialog.cpp
    ../src/external_object_dialog.h
    ../src/form_field_dialog.cpp
    ../src/form_group_dialog.cpp
    ../src/form_button_dialog.cpp
    ../src/form_decoration_dialog.cpp
    ../src/form_pages_dialog.cpp
    ../src/form_view.cpp
    ../src/form_view.h
    ../src/form_command_dialog.cpp
    ../src/form_command_dialog.h
    ../src/template_dialog.cpp
    ../src/template_dialog.h
    ../src/object_inspector.cpp
    ../src/object_inspector.h
    test_form_layout.cpp
    test_form_command_bar.cpp
    test_form_checks.cpp
    test_form_pictures.cpp
    test_form_table.cpp
    test_form_editor.cpp
    ../src/formui/form_layout.cpp
    ../src/formui/form_icons.cpp
    ../src/formui/form_pictures.cpp
    ../src/formui/form_table.cpp
    ../src/formui/form_fields.cpp
    ../src/formui/form_buttons.cpp
    ../src/formui/form_containers.cpp
    ../src/formui/form_menu.cpp
    ../src/formui/form_indicators.cpp
    test_form_menu.cpp
    test_mxl_editor.cpp
    test_mxl_xml.cpp
    ../src/mxledit/mxl_xml.cpp
    ../src/mxledit/mxl_xml.h
    ../src/mxledit/mxl_layout.cpp
    ../src/mxledit/mxl_layout.h
    ../src/mxledit/mxl_render.cpp
    ../src/mxledit/mxl_render.h
    ../src/mxledit/mxl_canvas.cpp
    ../src/mxledit/mxl_canvas.h
    ../src/mxledit/mxl_format_bar.cpp
    ../src/mxledit/mxl_format_bar.h
    ../src/mxledit/mxl_editor.cpp
    ../src/mxledit/mxl_editor.h
    ../src/mxledit/mxl_dialogs.cpp
    ../src/mxledit/mxl_dialogs.h)

target_include_directories(v8_designer_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/tests
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    # Подпись сборки генерируется при настройке в каталог приложения.
    ${V8_BUILD_STAMP_DIR})

target_link_libraries(v8_designer_tests PRIVATE v8::formdesign v8::metadata v8::mxl
    Qt6::Widgets)
if(TARGET Qt6::Svg)
    target_link_libraries(v8_designer_tests PRIVATE Qt6::Svg)
    target_compile_definitions(v8_designer_tests PRIVATE V8_WITH_QT_SVG=1)
endif()
if(WIN32)
    target_link_libraries(v8_designer_tests PRIVATE dwmapi)
endif()

add_test(NAME v8_designer_tests COMMAND v8_designer_tests)

# Тесты лежат в том же каталоге, что и v8designer: им нужен тот же Qt, а не
# app-local копия из vcpkg-дерева (ADR-0129).
if(COMMAND v8_deploy_qt_runtime)
    v8_deploy_qt_runtime(v8_designer_tests)
endif()
