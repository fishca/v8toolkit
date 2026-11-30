#include "v8/metadata/object_view.h"

#include <array>
#include <cstddef>
#include <utility>

#include "v8/base/string_utils.h"

namespace v8::metadata::cf {
namespace {

std::u16string numberText(std::size_t value) {
    // Разряды разделяются пробелом, как в остальных числах конфигуратора.
    const std::string digits = std::to_string(value);
    std::string grouped;
    grouped.reserve(digits.size() + digits.size() / 3);
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) {
            grouped.push_back(' ');
        }
        grouped.push_back(digits[i]);
    }
    return base::fromUtf8(grouped);
}

/// Fill check of an attribute as 1C words the three possible values; -1 stands
/// for "no rule" and produces an empty suffix.
std::u16string fillCheckingText(int value) {
    switch (value) {
    case 0:
        return u"не проверять";
    case 1:
        return u"ошибка";
    case 2:
        return u"предупреждение";
    default:
        return {};
    }
}

/// Value of one composition entry: the type, then the fill check rule.  The
/// default rule ("не проверять") is stored explicitly for every attribute, so
/// only a real rule is spelled out — otherwise the column turns into noise.
/// Forms, templates and commands have no type, so a synonym that differs from
/// the name is the useful value; a tabular section shows nothing here and keeps
/// its attributes as nested rows.
std::u16string entryValue(const Entry& entry) {
    std::u16string value = entry.typeText;
    if (entry.fillChecking > 0) {
        if (!value.empty()) {
            value += u" · ";
        }
        value += u"проверка заполнения: " + fillCheckingText(entry.fillChecking);
    }
    if (value.empty() && entry.synonym != entry.name) {
        value = entry.synonym;
    }
    return value;
}

PropertyRow entryRow(const Entry& entry) {
    PropertyRow row;
    row.title = entry.displayName();
    row.value = entryValue(entry);
    row.children.reserve(entry.children.size());
    for (const Entry& child : entry.children) {
        row.children.push_back(entryRow(child));
    }
    return row;
}

PropertySection compositionSection(const Section& section) {
    PropertySection page;
    page.title = section.title;
    page.rows.reserve(section.entries.size());
    for (const Entry& entry : section.entries) {
        page.rows.push_back(entryRow(entry));
    }
    return page;
}

/// Order 1C follows in the object's tree: data tables first, then forms,
/// templates and commands.  The palette uses the same order, so switching
/// between the tree and the properties never surprises the reader.
constexpr std::array<SectionKind, 12> kCompositionOrder = {
    SectionKind::Attributes,     SectionKind::TabularSections, SectionKind::Dimensions,
    SectionKind::Resources,      SectionKind::Values,          SectionKind::Columns,
    SectionKind::JournalColumns, SectionKind::AccountingFlags, SectionKind::SubcontoFlags,
    SectionKind::Forms,          SectionKind::Templates,       SectionKind::Commands,
};

const Section* findSection(const Object& object, SectionKind kind) {
    for (const Section& section : object.sections) {
        if (section.kind == kind && !section.isEmpty()) {
            return &section;
        }
    }
    return nullptr;
}

PropertySection mainSection(const Object& object) {
    PropertySection page;
    page.title = u"Основные";

    // Строки идут в порядке палитры 1С и не пропускаются: пустое поле — это
    // тоже сведение об объекте, а скачущий набор строк мешает читать.
    PropertyRow name;
    name.title = u"Имя";
    name.value = object.displayName();
    page.rows.push_back(std::move(name));

    page.rows.push_back(PropertyRow{u"Синоним", object.synonym, {}});
    page.rows.push_back(PropertyRow{u"Комментарий", object.comment, {}});
    if (!object.typeTitle.empty() && !object.name.empty()) {
        page.rows.push_back(PropertyRow{u"Полное имя", object.typeTitle + u"." + object.name, {}});
    }
    return page;
}

PropertySection moduleSection(Reader& reader, const Object& object) {
    PropertySection page;
    page.title = u"Модули";
    for (const ObjectModule& module : reader.objectModules(object)) {
        std::u16string value;
        if (!module.present) {
            value = u"нет в файле";
        } else if (module.text.empty()) {
            value = u"пусто";
        } else {
            value = numberText(module.text.size()) + u" симв.";
        }
        page.rows.push_back(PropertyRow{module.title, std::move(value), {}});
    }
    return page;
}

PropertySection otherSection(const Object& object) {
    PropertySection page;
    page.title = u"Прочее";
    if (!object.typeTitle.empty()) {
        page.rows.push_back(PropertyRow{u"Вид", object.typeTitle, {}});
    }
    if (!object.categoryTitle.empty()) {
        page.rows.push_back(PropertyRow{u"Коллекция", object.categoryTitle, {}});
    }
    page.rows.push_back(PropertyRow{u"GUID", object.guid, {}});
    page.rows.push_back(PropertyRow{
        u"Элемент в файле", object.elementFound ? object.elementName : u"не найден", {}});
    return page;
}

} // namespace

bool ObjectView::isEmpty() const {
    return sections.empty();
}

const PropertySection* ObjectView::section(std::u16string_view name) const {
    for (const PropertySection& page : sections) {
        if (base::equalsIgnoreCase(page.title, name)) {
            return &page;
        }
    }
    return nullptr;
}

ObjectView buildObjectView(Reader& reader, Object& object) {
    ObjectView view;
    view.title = object.typeTitle.empty() ? object.displayName()
                                          : object.typeTitle + u" " + object.displayName();
    view.collectionTitle = object.categoryTitle;

    if (!object.sectionsLoaded) {
        reader.loadSections(object);
    }

    view.sections.push_back(mainSection(object));
    for (const SectionKind kind : kCompositionOrder) {
        if (const Section* section = findSection(object, kind)) {
            view.sections.push_back(compositionSection(*section));
        }
    }
    const PropertySection modules = moduleSection(reader, object);
    if (!modules.isEmpty()) {
        view.sections.push_back(modules);
    }
    view.sections.push_back(otherSection(object));
    return view;
}

} // namespace v8::metadata::cf
