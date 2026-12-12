#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "v8/metadata/cf_text.h"

namespace v8::metadata {

/// Один обработчик события элемента управляемой формы: имя события платформы
/// (`OnChange`, `StartChoice`, …) и процедура модуля формы.  В XML-выгрузке это
/// `<Events><Event name="…">обработчик</Event></Events>`, в двоичной записи —
/// пара `GUID события` + имя процедуры (замер ADR-0191).
struct FormEventBinding {
    std::u16string name;
    std::u16string handler;
};

/// Имя события по GUID из записи формы.  Пустая строка — GUID не измерен
/// (в корпусе УТ 11.5.22 таких не осталось: измерены все 74 имени `Form.xml`).
std::u16string formEventName(std::u16string_view guid);

/// GUID события по виду элемента (`InputField`, `Table`, `Form`, …) и имени
/// события.  Пустая строка — сочетание не измерено: событие другого элемента
/// или опечатка в имени.  `documentForm` выбирает вариант событий записи
/// объекта: у форм документов `BeforeWrite` и `BeforeWriteAtServer` платформа
/// пишет другими GUID-ами, чем у остальных форм (замер ADR-0191).
std::u16string formEventGuid(std::u16string_view tag, std::u16string_view name,
                             bool documentForm = false);

/// Запись набора обработчиков двоичной формы:
/// `{n, (GUID, "обработчик")×n, 1, 0, (GUID, 0, 1)×n}` — замер ADR-0191.
/// `n` — первое поле, поэтому запись узнаётся по форме, а не по месту: у поля
/// ввода один набор лежит в узле элемента (событие `OnChange`), второй — в узле
/// расположения (выбор, очистка, окончание ввода).
bool isFormEventRecord(const cf::TextNode& node);

/// Разбирает запись набора: пары `GUID` → имя процедуры.  Неизмеренный GUID
/// даёт имя `Event.<guid>`, чтобы обработчик не терялся молча.
void appendFormEventRecord(const cf::TextNode& record,
                           std::vector<FormEventBinding>* out);

/// Собирает обработчики события элемента: обход на два уровня вглубь, но без
/// захода во вложенные элементы (контекстное меню, расширенная подсказка) —
/// иначе их обработчики попали бы в родителя.
void readFormEvents(const cf::TextNode& node, std::vector<FormEventBinding>* out);

/// Запись набора обработчиков в двоичной форме: пары `GUID` + имя процедуры и
/// хвост `1, 0, (GUID, 0, 1)×n`.  События, для которых нет GUID-а у этого вида
/// элемента, пропускаются — `skipped` получает их число.
cf::TextNode makeFormEventRecord(const std::vector<FormEventBinding>& events,
                                 std::u16string_view tag, bool documentForm,
                                 int* skipped = nullptr);

/// Место записи набора обработчиков внутри записи элемента формы: индекс
/// контейнера-потомка и индекс записи в нём.  `container == npos` — запись
/// лежит среди прямых полей самого элемента (у поля ввода это поле 40 с
/// `OnChange`), иначе — в узле расположения (`container` — его номер среди
/// полей элемента, у поля ввода узел `{36,…}` и в нём поле 36 — ADR-0191).
/// Вложенные элементы (контекстное меню, расширенная подсказка) в обход не
/// попадают: у них тот же вид записи, но обработчики принадлежат им.
struct FormEventSlot {
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);
    std::size_t container = npos;
    std::size_t record = 0;
};

/// Записи набора внутри элемента в порядке платформы: сначала прямые поля
/// узла (у поля ввода `OnChange`), затем записи узла расположения.
std::vector<FormEventSlot> formEventSlots(const cf::TextNode& item);

/// Правка набора обработчиков: поставить или заменить по имени события
/// (`set`), снять перечисленные (`remove`), снять все (`clear`).  Порядок
/// правки — `clear`, затем `remove`, затем `set`: так `--event X=Процедура`
/// вместе с `--remove-event X` оставляет обработчик, а не снимает его.
struct FormEventEdit {
    std::vector<FormEventBinding> set;
    std::vector<std::u16string> remove;
    bool clear = false;
    bool empty() const { return set.empty() && remove.empty() && !clear; }
};

/// Применяет правку к текущему набору: заменяет обработчик с тем же именем
/// события или дописывает его в конец, чтобы порядок в записи оставался
/// порядком платформы (новое событие — последним).
std::vector<FormEventBinding> applyFormEventEdit(
    const std::vector<FormEventBinding>& current, const FormEventEdit& edit);

} // namespace v8::metadata
