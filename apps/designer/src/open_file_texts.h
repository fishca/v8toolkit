#pragma once

#include <QString>

/// Тексты пункта открытия файла в конфигураторе.  Один пункт открывает и
/// файловую базу 1CD, и конфигурацию .cf/.cfe, и внешнюю обработку/отчёт
/// .epf/.erf, поэтому подписи и подсказки не привязаны к одному формату
/// (шаг A1 плана внешних обработок и отчётов).
namespace v8::designer::texts {

inline QString openFileAction() {
    return QStringLiteral("Открыть файл…");
}

inline QString openFileDialogTitle() {
    return QStringLiteral("Открыть файл (1CD, .cf, .cfe, .epf, .erf)");
}

inline QString openFileStatusTip() {
    return QStringLiteral("Открыть базу 1CD, конфигурацию .cf/.cfe, "
                          "внешнюю обработку .epf или отчёт .erf");
}

/// Строка меню и подсказка в дереве/инспекторе.
inline QString openFileHint() {
    return QStringLiteral("Файл → Открыть файл… (Ctrl+O) — "
                          "1CD, .cf, .cfe, .epf, .erf");
}

inline QString openFileStartupStatus() {
    return QStringLiteral("Готово. Файл не открыт — откройте файл (Ctrl+O) "
                          "или создайте новую базу (Ctrl+N).");
}

}  // namespace v8::designer::texts
