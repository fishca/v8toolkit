# Команда `mxl` вынесена в библиотеку: тот же код проверяют тесты, не запуская
# процесс и не читая stdout.  Сборка CLI от этого не меняется.
add_library(v8_cli_mxl STATIC src/mxl_command.cpp)

add_library(v8::cli_mxl ALIAS v8_cli_mxl)

target_include_directories(v8_cli_mxl PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>)

target_link_libraries(v8_cli_mxl PUBLIC v8::mxl)

add_executable(v8tool src/main.cpp)

target_link_libraries(v8tool PRIVATE v8_cli_mxl v8::bsl v8::metadata v8::storage v8::form
    v8::mxl)

if(MSVC)
    set_target_properties(v8tool PROPERTIES LINK_FLAGS "/SUBSYSTEM:CONSOLE")
elseif(MINGW)
    # На Windows точка входа — wmain (Unicode-аргументы командной строки);
    # MinGW выбирает её только с -municode, иначе линковщик ищет WinMain.
    target_compile_options(v8tool PRIVATE -municode)
    target_link_options(v8tool PRIVATE -municode)
endif()
