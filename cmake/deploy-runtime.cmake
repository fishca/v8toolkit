# deploy-runtime.cmake — кладёт рядом с exe все несистемные DLL, от которых он
# зависит транзитивно: рантайм MinGW (libgcc_s_seh-1, libstdc++-6,
# libwinpthread-1) и сторонние библиотеки Qt из того же каталога `bin`, где
# лежит Qt6Core.dll (ICU, PCRE2, zlib, zstd, freetype, harfbuzz и прочее).
#
# Зачем это отдельным шагом.  `v8_deploy_qt_runtime` копирует только DLL самого
# Qt и плагины платформы — так каталог сборки запускается, если в PATH есть
# каталог MSYS2/mingw64/bin.  Для MinGW-сборки этого мало: у exe и у Qt6Core.dll
# есть свои несистемные зависимости, и без них двойной клик по exe даёт
# «Не удаётся продолжить выполнение кода, поскольку система не обнаружила
# libgcc_s_seh-1.dll» (см. ADR-0129).
#
# Запускается из add_custom_command(TARGET … POST_BUILD):
#   cmake -DEXECUTABLE=<exe> -DDESTINATION=<каталог exe>
#         -DQT_BIN=<каталог Qt bin> -DCOMPILER_BIN=<каталог компилятора>
#         -DOBJDUMP=<путь к objdump>
#         -P cmake/deploy-runtime.cmake
#
# Каталоги поиска передаются отдельными переменными, а не списком: символы «;»
# и «|» в аргументах COMMAND проходят через cmd.exe с искажениями.

if(NOT EXISTS "${EXECUTABLE}")
    message(FATAL_ERROR "deploy-runtime: нет исполняемого файла ${EXECUTABLE}")
endif()
if(NOT EXISTS "${OBJDUMP}")
    message(WARNING "deploy-runtime: не найден objdump (${OBJDUMP}), DLL не скопированы")
    return()
endif()

set(SEARCH_DIRS "${QT_BIN}" "${COMPILER_BIN}")
file(MAKE_DIRECTORY "${DESTINATION}")

# Обход в ширину по таблицам импорта: exe → Qt6Core.dll → ICU → …  Файл
# считается один раз по имени: этого хватает, чтобы не зациклиться на
# взаимных зависимостях DLL.
set(pending "${EXECUTABLE}")
set(seen "")
set(copied "")
while(pending)
    list(POP_FRONT pending file)
    get_filename_component(name "${file}" NAME)
    string(TOLOWER "${name}" name_key)
    if(name_key IN_LIST seen)
        continue()
    endif()
    list(APPEND seen "${name_key}")

    execute_process(
        COMMAND "${OBJDUMP}" -p "${file}"
        OUTPUT_VARIABLE dump
        ERROR_QUIET
        RESULT_VARIABLE objdump_result)
    if(NOT objdump_result EQUAL 0)
        continue()
    endif()
    string(REPLACE "\r" "" dump "${dump}")
    string(REPLACE "\n" ";" lines "${dump}")
    foreach(line IN LISTS lines)
        if(NOT line MATCHES "DLL Name:[ \t]+(.+)$")
            continue()
        endif()
        set(dependency "${CMAKE_MATCH_1}")
        string(STRIP "${dependency}" dependency)
        if(dependency STREQUAL "")
            continue()
        endif()
        string(TOLOWER "${dependency}" dependency_key)
        if(dependency_key IN_LIST seen)
            continue()
        endif()
        # DLL, уже лежащая рядом с exe, важнее любой другой: загрузчик Windows
        # найдёт её первой, поэтому смотрим зависимости и у неё, но не
        # подменяем чужую копию.
        if(EXISTS "${DESTINATION}/${dependency}")
            list(APPEND pending "${DESTINATION}/${dependency}")
            continue()
        endif()
        set(source "")
        foreach(directory IN LISTS SEARCH_DIRS)
            if(EXISTS "${directory}/${dependency}")
                set(source "${directory}/${dependency}")
                break()
            endif()
        endforeach()
        if(source STREQUAL "")
            # Системная DLL Windows (kernel32, d3d9, dwrite, …) — копировать
            # её не нужно и нельзя.
            continue()
        endif()
        file(COPY_FILE "${source}" "${DESTINATION}/${dependency}" ONLY_IF_DIFFERENT)
        list(APPEND copied "${dependency}")
        list(APPEND pending "${source}")
    endforeach()
endwhile()

list(LENGTH copied copied_count)
if(copied_count GREATER 0)
    get_filename_component(executable_name "${EXECUTABLE}" NAME)
    message(STATUS "deploy-runtime: ${executable_name} — скопировано ${copied_count} DLL")
endif()
