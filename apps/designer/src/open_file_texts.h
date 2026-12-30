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

/// Фильтры общего диалога «Открыть файл…».  Первым идёт общий фильтр:
/// иначе Windows-диалог по умолчанию показывает только 1CD и внешнюю
/// обработку из списка форматов выбрать нельзя без переключения фильтра.
inline QString openFileFilters() {
    return QStringLiteral("Все поддерживаемые файлы (*.1CD *.1cd *.cf *.cfe *.epf *.erf);;"
                          "Файловые базы 1С (*.1CD *.1cd);;"
                          "Конфигурации (*.cf *.cfe *.epf *.erf);;"
                          "Все файлы (*)");
}

inline QString openFileStatusTip() {
    return QStringLiteral("Открыть базу 1CD, конфигурацию .cf/.cfe, "
                          "внешнюю обработку .epf или отчёт .erf");
}

/// Прямые пункты меню для файлов внешних объектов: не требуется догадываться,
/// что .epf и .erf открываются через общий пункт выбора файла.
inline QString openExternalAction(bool report) {
    return report ? QStringLiteral("Открыть внешний отчёт…")
                  : QStringLiteral("Открыть внешнюю обработку…");
}

inline QString openExternalDialogTitle(bool report) {
    return report ? QStringLiteral("Открыть внешний отчёт")
                  : QStringLiteral("Открыть внешнюю обработку");
}

inline QString openExternalFilters() {
    return QStringLiteral("Внешние обработки и отчёты 1С (*.epf *.erf);;Все файлы (*)");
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
