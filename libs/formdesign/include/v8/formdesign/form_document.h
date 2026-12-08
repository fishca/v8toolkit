#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "v8/base/guid.h"
#include "v8/form/form.h"

/// Редактируемая модель управляемой формы для конструктора.
///
/// Модель намеренно не зависит от Qt: её операции и валидацию можно проверить
/// обычными unit-тестами, а конфигуратор и будущий редактор форм используют
/// один и тот же документ.  Элементы повторяют поля `v8::form::Item`, к которым
/// добавлены стабильный GUID (выделение, undo, хранение) и свойства,
/// необходимые конструктору.
namespace v8::formdesign {

/// Как раскладывает содержимое группа.  В управляемых формах 1С координат
/// элементов нет: положение задаётся контейнером, поэтому вертикальная и
/// горизонтальная группа — основные способы компоновки.
enum class GroupLayout { Vertical, Horizontal };

/// Вид кнопки формы: обычная, по умолчанию и плоская командной панели.
enum class ButtonKind { Normal, Primary, Flat };

struct Element {
    v8::base::Guid id;
    v8::form::ItemType type = v8::form::ItemType::Other;
    v8::form::FieldKind fieldKind = v8::form::FieldKind::Input;
    ButtonKind buttonKind = ButtonKind::Normal;

    std::u16string name;
    std::u16string title;
    std::u16string tooltip;
    /// Имя реквизита формы, к которому привязано поле.  Пусто — без привязки.
    std::u16string dataPath;

    bool visible = true;
    bool showTitle = true;
    v8::form::TitleLocation titleLocation = v8::form::TitleLocation::Auto;
    GroupLayout layout = GroupLayout::Vertical;
    v8::form::GroupRepresentation representation = v8::form::GroupRepresentation::Weak;
    bool collapsible = false;

    /// Ширина в единицах формы 1С (десятые доли пикселя); -1 — автоматически.
    int widthUnits = -1;

    std::vector<std::u16string> choiceItems;
    std::vector<Element> children;
};

/// Реквизит формы: имя, синоним и подсказка типа.  Полноценной модели типов
/// пока нет, поэтому тип хранится строкой, как в существующем просмотрщике.
struct Attribute {
    std::u16string name;
    std::u16string synonym;
    std::u16string typeHint;
};

/// Документ формы.  Пустой parentId в методах означает корень формы.
struct FormDocument {
    std::u16string title = u"Новая форма";
    std::vector<Element> items;
    std::vector<Attribute> attributes;

    const Element* find(const v8::base::Guid& id) const;
    Element* find(const v8::base::Guid& id);

    /// Родитель элемента или nullptr, если элемент в корне или не найден.
    const Element* parentOf(const v8::base::Guid& id) const;
    Element* parentOf(const v8::base::Guid& id);

    /// Индекс элемента среди соседей; -1, если элемент не найден.
    int indexOf(const v8::base::Guid& id) const;

    /// Вставляет элемент в контейнер `parentId` (пустой GUID — корень).
    /// Индекс ограничивается размером контейнера; при недопустимом родителе
    /// или пустом id возвращает false.
    bool insert(const v8::base::Guid& parentId, std::size_t index, Element element);

    /// Удаляет элемент вместе с потомками.  Корень удалить нельзя.
    bool remove(const v8::base::Guid& id);

    /// Переносит элемент в другой контейнер или на другую позицию.
    /// Перемещение контейнера внутрь самого себя запрещено.
    bool move(const v8::base::Guid& id, const v8::base::Guid& newParentId, std::size_t index);

    /// Копирует элемент со всеми потомками, выдаёт новые GUID и вставляет
    /// копию сразу после оригинала.  Имена делаются уникальными.
    /// Возвращает GUID копии или пустой GUID при ошибке.
    v8::base::Guid duplicate(const v8::base::Guid& id);

    /// Вставляет копию поддерева в контейнер `parentId` на позицию `index`
    /// (пустой GUID — корень формы).  Как и duplicate, копия получает новые
    /// GUID и уникальные имена, поэтому её можно вставить в любое место формы,
    /// в том числе в другой контейнер (вставка из буфера обмена).
    /// Возвращает GUID корня копии или пустой GUID, если контейнер не принимает
    /// элемент такого вида.
    v8::base::Guid insertCopy(const v8::base::Guid& parentId, std::size_t index,
                              const Element& source);

    /// Свободное имя элемента: `base`, `base2`, `base3`, …
    std::u16string uniqueName(std::u16string_view base) const;

    /// Свободное имя реквизита формы.
    std::u16string uniqueAttributeName(std::u16string_view base) const;

    /// Проверяет структуру и данные.  При ошибке пишет объяснение в `error`.
    bool validate(std::u16string* error = nullptr) const;

    /// Допустим ли дочерний элемент данного типа в контейнере.
    static bool canContain(v8::form::ItemType parent, v8::form::ItemType child);

    /// Допустим ли элемент верхнего уровня формы.
    static bool canBeRootChild(v8::form::ItemType type);

    /// Удаляет все элементы с пустыми/повторяющимися именами, добавляя
    /// числовой суффикс.  Используется после загрузки документа.
    void normalizeNames();

    /// Удаляет реквизит и очищает привязки полей к нему.
    bool removeAttribute(std::size_t index);
};

/// Фабрика элемента с осмысленными значениями по умолчанию и новым GUID.
Element makeElement(v8::form::ItemType type,
                    v8::form::FieldKind fieldKind = v8::form::FieldKind::Input,
                    ButtonKind buttonKind = ButtonKind::Normal);

/// Может ли тип быть контейнером (группа или таблица).
bool isContainer(v8::form::ItemType type);

/// Базовое имя для нового элемента: «Группа», «Поле», «Кнопка», …
std::u16string defaultElementName(v8::form::ItemType type,
                                  v8::form::FieldKind fieldKind = v8::form::FieldKind::Input);

/// Человекочитаемое название вида элемента для дерева конструктора.
std::u16string designerKindTitle(const Element& element);

} // namespace v8::formdesign
