#include "v8/metadata/configuration.h"

#include <utility>

#include "v8/base/string_utils.h"

namespace v8::metadata {
namespace {

bool isAsciiLetter(char16_t ch) {
    return (ch >= u'a' && ch <= u'z') || (ch >= u'A' && ch <= u'Z');
}

bool isCyrillicLetter(char16_t ch) {
    return (ch >= u'А' && ch <= u'я') || ch == u'Ё' || ch == u'ё';
}

bool isLetter(char16_t ch) {
    return isAsciiLetter(ch) || isCyrillicLetter(ch);
}

bool isDigit(char16_t ch) {
    return ch >= u'0' && ch <= u'9';
}

base::Guid fixedGuid(std::u16string_view text) {
    const auto guid = base::Guid::parse(text);
    return guid.has_value() ? *guid : base::Guid::generate();
}

MetadataObject makeObject(ObjectKind kind, std::u16string name, std::u16string synonym,
                          std::u16string_view guid) {
    MetadataObject object;
    object.id = fixedGuid(guid);
    object.kind = kind;
    object.name = std::move(name);
    object.synonym = std::move(synonym);
    return object;
}

} // namespace

std::u16string objectKindName(ObjectKind kind) {
    switch (kind) {
    case ObjectKind::Catalog:
        return u"Справочник";
    case ObjectKind::Document:
        return u"Документ";
    case ObjectKind::CommonModule:
        return u"Общий модуль";
    case ObjectKind::Enum:
        return u"Перечисление";
    }
    return u"Объект";
}

MetadataObject& Configuration::addObject(ObjectKind kind, std::u16string objectName,
                                         std::u16string objectSynonym) {
    MetadataObject object;
    object.id = base::Guid::generate();
    object.kind = kind;
    object.name = std::move(objectName);
    object.synonym = std::move(objectSynonym);
    objects.push_back(std::move(object));
    return objects.back();
}

const MetadataObject* Configuration::findObject(std::u16string_view objectName) const {
    for (const MetadataObject& object : objects) {
        if (base::equalsIgnoreCase(object.name, objectName)) {
            return &object;
        }
    }
    return nullptr;
}

bool isValidIdentifier(std::u16string_view name) {
    if (name.empty()) {
        return false;
    }
    if (!isLetter(name.front()) && name.front() != u'_') {
        return false;
    }
    for (std::size_t i = 1; i < name.size(); ++i) {
        const char16_t ch = name[i];
        if (!isLetter(ch) && !isDigit(ch) && ch != u'_') {
            return false;
        }
    }
    return true;
}

Configuration demoConfiguration() {
    Configuration configuration;
    configuration.name = u"УправлениеТорговлейДемо";
    configuration.synonym = u"Демонстрационная конфигурация";
    configuration.version = u"0.1.0";

    MetadataObject catalogs = makeObject(ObjectKind::Catalog, u"Товары", u"Товары",
                                         u"6f4b8e2a-1c3d-4e5f-8a9b-0c1d2e3f4a5b");
    catalogs.attributes = {
        {u"Наименование", u"Наименование", u"Строка"},
        {u"Цена", u"Цена", u"Число"},
        {u"Остаток", u"Остаток", u"Число"},
    };
    configuration.objects.push_back(catalogs);

    MetadataObject counterparties = makeObject(ObjectKind::Catalog, u"Контрагенты", u"Контрагенты",
                                               u"7a5c9f3b-2d4e-4f6a-9b0c-1d2e3f4a5b6c");
    counterparties.attributes = {
        {u"Наименование", u"Наименование", u"Строка"},
        {u"ИНН", u"ИНН", u"Строка"},
    };
    configuration.objects.push_back(counterparties);

    MetadataObject sale = makeObject(ObjectKind::Document, u"Продажа", u"Продажа товаров",
                                     u"8b6d0a4c-3e5f-4a7b-8c1d-2e3f4a5b6c7d");
    sale.attributes = {
        {u"Дата", u"Дата", u"Дата"},
        {u"Контрагент", u"Контрагент", u"СправочникСсылка.Контрагенты"},
        {u"Сумма", u"Сумма", u"Число"},
    };
    configuration.objects.push_back(sale);

    MetadataObject module = makeObject(ObjectKind::CommonModule, u"ОбщегоНазначения",
                                       u"Общие функции", u"9c7e1b5d-4f6a-4b8c-9d2e-3f4a5b6c7d8e");
    configuration.objects.push_back(module);

    MetadataObject statuses = makeObject(ObjectKind::Enum, u"СтатусыЗаказа", u"Статусы заказа",
                                         u"0d8f2c6e-5a7b-4c9d-8e3f-4a5b6c7d8e9f");
    statuses.attributes = {
        {u"Новый", u"Новый", u"ПеречислениеСсылка"},
        {u"ВРаботе", u"В работе", u"ПеречислениеСсылка"},
        {u"Закрыт", u"Закрыт", u"ПеречислениеСсылка"},
    };
    configuration.objects.push_back(statuses);

    return configuration;
}

} // namespace v8::metadata
