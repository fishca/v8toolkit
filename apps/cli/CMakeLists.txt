add_executable(v8tool src/main.cpp)

target_link_libraries(v8tool PRIVATE v8::bsl)

if(MSVC)
    set_target_properties(v8tool PROPERTIES LINK_FLAGS "/SUBSYSTEM:CONSOLE")
endif()
