add_library(v8_metadata STATIC
    src/cf_catalog.cpp
    src/cf_configuration.cpp
    src/cf_source.cpp
    src/cf_text.cpp
    src/config_writer.cpp
    src/exchange_plan_attributes.inc
    src/exchange_plan_forms.inc
    src/exchange_plan_tabulars.inc
    src/exchange_plan_commands.inc
    src/filter_criteria.inc
    src/form_events.cpp
    src/event_subscriptions.inc
    src/db_schema.cpp
    src/external_object.cpp
    src/platform_cache.cpp
    src/configuration.cpp
    src/edt_project.cpp
    src/configuration_template.cpp
    src/object_view.cpp)

add_library(v8::metadata ALIAS v8_metadata)

target_include_directories(v8_metadata PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

target_link_libraries(v8_metadata PUBLIC v8::base v8::storage v8::xml)
