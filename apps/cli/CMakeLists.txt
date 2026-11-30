add_executable(v8tool src/main.cpp)

target_link_libraries(v8tool PRIVATE v8::bsl v8::metadata v8::storage v8::form v8::mxl)

if(MSVC)
    set_target_properties(v8tool PROPERTIES LINK_FLAGS "/SUBSYSTEM:CONSOLE")
elseif(MINGW)
    # На Windows точка входа — wmain (Unicode-аргументы командной строки);
    # MinGW выбирает её только с -municode, иначе линковщик ищет WinMain.
    target_compile_options(v8tool PRIVATE -municode)
    target_link_options(v8tool PRIVATE -municode)
endif()
