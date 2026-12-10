// Проверка согласованности табличного документа.
//
// Нужна перед записью: правка может оставить ссылку на несуществующий формат,
// пересекающиеся объединения или область без границ, и тогда платформа
// откроет файл с ошибкой. Проверка не правит документ — она объясняет, что не
// так.

#pragma once

#include <string>
#include <vector>

#include "v8/mxl/mxl_document.h"

namespace v8::mxl {

struct Issue {
    enum class Severity {
        Error,   // документ нельзя писать
        Warning  // записать можно, но поведение не то, что ждали
    };

    Severity severity = Severity::Error;
    std::u16string text;

    bool isError() const {
        return severity == Severity::Error;
    }
};

// Все найденные расхождения; пусто — документ согласован.
std::vector<Issue> validate(const Document& document);

// Есть ли среди расхождений ошибки (предупреждения запись не запрещают).
bool hasErrors(const std::vector<Issue>& issues);

// Объяснение одной строкой: «3 ошибки, 1 предупреждение».
std::u16string summarize(const std::vector<Issue>& issues);

} // namespace v8::mxl
