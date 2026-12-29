qt_standard_project_setup()

# Qlementine — современный QStyle для Qt Widgets (MIT).  Библиотека нужна
# только конфигуратору, поэтому подключается здесь, а не в корне: CLI и
# тесты собираются без Qt, если UI выключен.  Версия зафиксирована тегом и
# SHA256, чтобы вид приложения не менялся от пересборки к пересборке.
option(V8_USE_QLEMENTINE "Build the Qt configurator with the Qlementine style" ON)
# SVG нужен не только стилю: картинки макетов платформы бывают SVG, а
# QImage::fromData читает их лишь через плагин формата, которого в пакете нет.
# Рисуем через Qt Svg напрямую, если модуль есть; иначе SVG будет заглушкой.
find_package(Qt6 QUIET COMPONENTS Svg)
if(V8_USE_QLEMENTINE)
    if(NOT TARGET Qt6::Svg)
        message(STATUS "Qt6 Svg not found: Qlementine disabled")
        set(V8_USE_QLEMENTINE OFF)
    elseif(Qt6_VERSION VERSION_LESS 6.9)
        # Qlementine 1.6.0 в README обещает Qt 6.8+, но Delegates.cpp включает
        # QPainterStateGuard, появившийся только в Qt 6.9. Без проверки сборка
        # на Qt 6.8 падает в чужом коде; оставляем запасной вид оболочки.
        message(STATUS "Qt ${Qt6_VERSION}: Qlementine needs Qt 6.9+; style disabled")
        set(V8_USE_QLEMENTINE OFF)
    endif()
endif()

if(V8_USE_QLEMENTINE)
    include(FetchContent)
    FetchContent_Declare(qlementine
        URL https://github.com/oclero/qlementine/archive/refs/tags/v1.6.0.tar.gz
        URL_HASH SHA256=91b0a94c4fc7ea29c4fbeb2d9894aec5d1cbcd654aa3389974bdf6933355a4ec
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        PATCH_COMMAND ${CMAKE_COMMAND}
            -DSOURCE_DIR=<SOURCE_DIR>
            -P ${CMAKE_CURRENT_LIST_DIR}/cmake/patch-qlementine.cmake)
    FetchContent_MakeAvailable(qlementine)
    # Чужой код не должен валить сборку своими предупреждениями: библиотека
    # сама включает -Werror.  Наши -Wall/-Wextra остаются, но не как ошибки.
    if(NOT MSVC)
        foreach(_qlementine_target qlementine qlementinestyleplugin)
            if(TARGET ${_qlementine_target})
                target_compile_options(${_qlementine_target} PRIVATE -Wno-error)
            endif()
        endforeach()
    endif()
endif()

file(GLOB V8_DESIGNER_ICON_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/metadata/*.png"
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/app/*.png")

# qt_add_resources требует относительный путь либо явный alias. Файлы лежат
# в двух каталогах, поэтому задаём alias по имени файла: :/icons/<name>.png.
foreach(icon_file IN LISTS V8_DESIGNER_ICON_FILES)
    get_filename_component(icon_name "${icon_file}" NAME)
    set_source_files_properties("${icon_file}" PROPERTIES QT_RESOURCE_ALIAS "${icon_name}")
endforeach()

# Подпись сборки: время настройки и SHA коммита.  Это единственный способ
# отличить запущенный exe от соседней старой сборки по снимку экрана — без неё
# «исправление не сработало» и «запущен вчерашний бинарник» выглядят одинаково
# (ADR-0128).  Настройка CMake перезапускается при правке CMakeLists, поэтому
# момент честно означает сборку, а SHA — коммит, из которого она собрана.
set(V8_BUILD_SHA "")
find_package(Git QUIET)
if(Git_FOUND)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" rev-parse --short=7 HEAD
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        RESULT_VARIABLE v8_git_result
        OUTPUT_VARIABLE V8_BUILD_SHA
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
    if(NOT v8_git_result EQUAL 0)
        set(V8_BUILD_SHA "")
    endif()
endif()
string(TIMESTAMP V8_BUILD_TIME "%d.%m.%Y %H:%M")
set(V8_BUILD_STAMP_DIR "${CMAKE_CURRENT_BINARY_DIR}")
configure_file(src/shell/v8_build_stamp.h.in
    "${V8_BUILD_STAMP_DIR}/v8_build_stamp.h"
    @ONLY)
# Подпись должна меняться вместе с коммитом, иначе после `git commit` без
# пересборки она врёт.  Журнал ссылок git обновляется при коммите и переключении
# ветки: CMake перезапускает настройку и берёт новый SHA.
if(EXISTS "${CMAKE_SOURCE_DIR}/.git/logs/HEAD")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_SOURCE_DIR}/.git/logs/HEAD")
endif()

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
    src/form_command_dialog.cpp
    src/form_command_dialog.h
  src/form_decoration_dialog.cpp
    src/form_pages_dialog.cpp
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
    src/template_dialog.cpp
    src/template_dialog.h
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
    src/external_object_dialog.cpp
    src/external_object_dialog.h
    src/cf_catalog.cpp
    src/cf_catalog.h
    src/common_module_dialog.h
    src/form_field_dialog.h
    src/form_group_dialog.h
    src/form_button_dialog.h
  src/form_decoration_dialog.h
    src/form_pages_dialog.h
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
    src/mxledit/mxl_layout.cpp
    src/mxledit/mxl_layout.h
    src/mxledit/mxl_render.cpp
    src/mxledit/mxl_render.h
    src/mxledit/mxl_canvas.cpp
    src/mxledit/mxl_canvas.h
    src/mxledit/mxl_format_bar.cpp
    src/mxledit/mxl_format_bar.h
    src/mxledit/mxl_editor.cpp
    src/mxledit/mxl_editor.h
    src/mxledit/mxl_xml.cpp
    src/mxledit/mxl_xml.h
    src/mxledit/mxl_dialogs.cpp
    src/mxledit/mxl_dialogs.h
    src/object_palette.cpp
    src/object_palette.h
    src/object_inspector.cpp
    src/object_inspector.h
    src/shell/build_info.cpp
    src/shell/build_info.h
    src/shell/theme.cpp
    src/shell/theme.h
    src/shell/chrome.cpp
    src/shell/chrome.h
    src/shell/metadata_tree.cpp
    src/shell/metadata_tree.h
    src/formui/form_style.h
    src/formui/form_theme.cpp
    src/formui/form_theme.h
    src/formui/form_icons.cpp
    src/formui/form_icons.h
    src/formui/form_pictures.cpp
    src/formui/form_pictures.h
    src/formui/form_fields.cpp
    src/formui/form_fields.h
    src/formui/form_layout.cpp
    src/formui/form_layout.h
    src/formui/form_buttons.cpp
    src/formui/form_buttons.h
    src/formui/form_containers.cpp
    src/formui/form_menu.cpp
    src/formui/form_containers.h
    src/formui/form_menu.h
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

target_include_directories(v8designer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${V8_BUILD_STAMP_DIR})

target_link_libraries(v8designer PRIVATE Qt6::Widgets v8::bsl v8::metadata v8::form
    v8::formdesign v8::mxl)

if(TARGET Qt6::Svg)
    target_link_libraries(v8designer PRIVATE Qt6::Svg)
    target_compile_definitions(v8designer PRIVATE V8_WITH_QT_SVG=1)
endif()

if(TARGET qlementine)
    target_link_libraries(v8designer PRIVATE qlementine)
    target_compile_definitions(v8designer PRIVATE V8_WITH_QLEMENTINE=1)
endif()

if(WIN32)
    # Тёмная шапка окна Windows 11: DwmSetWindowAttribute.
    target_link_libraries(v8designer PRIVATE dwmapi)
endif()

# Запуск прямо из каталога сборки: рядом с exe должны лежать DLL того самого Qt,
# с которым мы слинковались, и весь их несистемный рантайм.  Своими силами этого
# не сделаешь — нужно vcpkg-исключение и копия собственного Qt (ADR-0129).
function(v8_deploy_qt_runtime target)
    if(NOT WIN32 OR NOT TARGET Qt6::Core)
        return()
    endif()
    # `vcpkg integrate install` включает app-local деплой MSBuild: он копирует
    # рядом с exe DLL по имени из vcpkg-дерева.  Там бывает другой Qt, чем у нас
    # в .lib, и приложение не запускается вовсе (0xC0000139 — нет экспорта).
    if(MSVC)
        set_target_properties(${target} PROPERTIES VS_GLOBAL_VcpkgApplocalDeps "false")
    endif()
    set(runtime $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Gui> $<TARGET_FILE:Qt6::Widgets>)
    if(TARGET Qt6::Svg)
        list(APPEND runtime $<TARGET_FILE:Qt6::Svg>)
    endif()
    set(plugins "")
    foreach(plugin IN ITEMS Qt6::QWindowsIntegrationPlugin Qt6::QOffscreenIntegrationPlugin)
        if(TARGET ${plugin})
            list(APPEND plugins $<TARGET_FILE:${plugin}>)
        endif()
    endforeach()
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${runtime}
            "$<TARGET_FILE_DIR:${target}>"
        VERBATIM)
    if(plugins)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:${target}>/platforms"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${plugins}
                "$<TARGET_FILE_DIR:${target}>/platforms"
            VERBATIM)
    endif()
    # MinGW-сборка Qt из MSYS2 тянет несистемные DLL, которых в списке выше
    # нет: libgcc_s_seh-1, libstdc++-6, libwinpthread-1 у exe, а у Qt6Core.dll —
    # ICU, PCRE2, zlib, zstd и прочее.  Скрипт обходит таблицы импорта и
    # копирует замыкание из каталога Qt и каталога компилятора (ADR-0129).
    if(MINGW)
        get_filename_component(compiler_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                "-DEXECUTABLE=$<TARGET_FILE:${target}>"
                "-DDESTINATION=$<TARGET_FILE_DIR:${target}>"
                "-DQT_BIN=$<TARGET_FILE_DIR:Qt6::Core>"
                "-DCOMPILER_BIN=${compiler_bin}"
                "-DOBJDUMP=${CMAKE_OBJDUMP}"
                -P "${CMAKE_SOURCE_DIR}/cmake/deploy-runtime.cmake"
            VERBATIM)
    endif()
endfunction()

v8_deploy_qt_runtime(v8designer)

if(V8_BUILD_TESTS)
    add_subdirectory(tests)
endif()

set_target_properties(v8designer PROPERTIES
    WIN32_EXECUTABLE ON)
