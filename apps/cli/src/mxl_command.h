// Команда `v8tool mxl …`: сборка и правка табличного документа 1С.
//
// Модуль отдельный от `main.cpp`, потому что у команды есть собственный разбор
// аргументов и собственный вывод: CLI пишет в консоль, тесты — в буфер, и один
// и тот же код проверяется без запуска процесса.
//
// Координаты — `A1`-стиль (1-based), как в редакторе макетов 1С. Диапазон —
// `A1:C3`; для областей ещё `1:3` (строки) и `A:C` (колонки).

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "v8/mxl/mxl_document.h"

namespace v8::cli {

// Куда команда пишет результат. Ошибка и обычная строка разделены, как у
// процессов: код возврата не зависит от того, куда смотрит читатель.
class MxlOutput {
public:
    virtual ~MxlOutput() = default;
    virtual void line(std::u16string_view text) = 0;
    virtual void error(std::u16string_view text) = 0;
};

// Общая сводка разобранного документа — для `mxl summary` и `cf mxl`.
void printMxlSummary(const v8::mxl::Document& document, MxlOutput* output);

// Выполняет `v8tool mxl …`. `args` — полная командная строка (args[0] —
// программа, args[1] — `mxl`, args[2] — подкоманда или файл). Аргументы в
// UTF-8.
//
// Коды возврата: 0 — успех, 1 — ошибка выполнения, 2 — ошибка в аргументах.
int runMxlCommand(const std::vector<std::string>& args, MxlOutput* output);

} // namespace v8::cli
