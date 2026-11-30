#include "cf_catalog.h"

#include <QSet>

namespace {

enum class Group {
    Common,
    TopLevel,
    DocumentsChild,
};

struct Definition {
    const char* guid;
    const char* title;
    const char* typeTitle;
    Group group;
    /// 1С не показывает эту ветку, если в конфигурации её нет.
    bool visible = true;
};

// Коллекции метаданных 1С:8 в порядке конфигуратора: «Общие», верхний
// уровень, затем подветки «Документов».
constexpr Definition kDefinitions[] = {
    // Общие.
    {"37f2fa9a-b276-11d4-9435-004095e12fc7", "Подсистемы", "Подсистема", Group::Common},
    {"0fe48980-252d-11d6-a3c7-0050bae0a776", "Общие модули", "Общий модуль", Group::Common},
    {"24c43748-c938-45d0-8d14-01424a72b11e", "Параметры сеанса", "Параметр сеанса", Group::Common},
    {"09736b02-9cac-4e3f-b4f7-d3e9576ab948", "Роли", "Роль", Group::Common},
    {"15794563-ccec-41f6-a83c-ec5f7b9a5bc1", "Общие реквизиты", "Общий реквизит", Group::Common},
    {"857c4a91-e5f4-4fac-86ec-787626f1c108", "Планы обмена", "План обмена", Group::Common},
    {"3e7bfcc0-067d-11d6-a3c7-0050bae0a776", "Критерии отбора", "Критерий отбора", Group::Common},
    {"4e828da6-0f44-4b5b-b1c0-a2b3cfe7bdcc", "Подписки на события", "Подписка на событие",
     Group::Common},
    {"11bdaf85-d5ad-4d91-bb24-aa0eee139052", "Регламентные задания", "Регламентное задание",
     Group::Common},
    {"6e6dc072-b7ac-41e7-8f88-278d25b6da2a", "Боты", "Бот", Group::Common},
    {"af547940-3268-434f-a3e7-e47d6d2638c3", "Функциональные опции", "Функциональная опция",
     Group::Common},
    {"30d554db-541e-4f62-8970-a1c6dcfeb2bc", "Параметры функциональных опций",
     "Параметр функциональной опции", Group::Common},
    {"c045099e-13b9-4fb6-9d50-fca00202971e", "Определяемые типы", "Определяемый тип",
     Group::Common},
    {"46b4cd97-fd13-4eaa-aba2-3bddd7699218", "Хранилища настроек", "Хранилище настроек",
     Group::Common},
    {"2f1a5187-fb0e-4b05-9489-dc5dd6412348", "Общие команды", "Общая команда", Group::Common},
    {"1c57eabe-7349-44b3-b1de-ebfeab67b47d", "Группы команд", "Группа команд", Group::Common},
    {"07ee8426-87f1-11d5-b99c-0050bae0a95d", "Общие формы", "Общая форма", Group::Common},
    // «Интерфейсы» 1С 8.3 оставила в «Общих» ради конфигураций, перенесённых
    // из 8.2: ветка стоит между «Общими формами» и «Общими макетами».
    {"39bddf6a-0c3c-452b-921c-d99cfa1c2f1b", "Интерфейсы", "Интерфейс", Group::Common, false},
    {"0c89c792-16c3-11d5-b96b-0050bae0a95d", "Общие макеты", "Общий макет", Group::Common},
    {"7dcd43d9-aca5-4926-b549-1842e6a4e8cf", "Общие картинки", "Общая картинка", Group::Common},
    {"cc9df798-7c94-4616-97d2-7aa0b7bc515e", "XDTO-пакеты", "XDTO-пакет", Group::Common},
    {"8657032e-7740-4e1d-a3ba-5dd6e8afb78f", "Web-сервисы", "Web-сервис", Group::Common},
    {"0fffc09c-8f4c-47cc-b41c-8d5c5a221d79", "HTTP-сервисы", "HTTP-сервис", Group::Common},
    {"d26096fb-7a5d-4df9-af63-47d04771fa9b", "WS-ссылки", "WS-ссылка", Group::Common},
    {"a7641777-7813-45c6-96ef-9d51587a6ac6", "WebSocket-клиенты", "WebSocket-клиент",
     Group::Common},
    {"bf3420b0-f6f9-41a0-b83a-fe9d4ab0b65d", "Сервисы интеграции", "Сервис интеграции",
     Group::Common},
    {"58848766-36ea-4076-8800-e91eb49590d7", "Элементы стиля", "Элемент стиля", Group::Common},
    {"3e5404af-6ef8-4c73-ad11-91bd2dfac4c8", "Стили", "Стиль", Group::Common},
    {"9cd510ce-abfc-11d4-9434-004095e12fc7", "Языки", "Язык", Group::Common},

    // Верхний уровень.
    {"0195e80c-b157-11d4-9435-004095e12fc7", "Константы", "Константа", Group::TopLevel},
    {"cf4abea6-37b2-11d4-940f-008048da11f9", "Справочники", "Справочник", Group::TopLevel},
    {"061d872a-5787-460e-95ac-ed74ea3a3e84", "Документы", "Документ", Group::TopLevel},
    {"4612bd75-71b7-4a5c-8cc5-2b0b65f9fa0d", "Журналы документов", "Журнал документов",
     Group::TopLevel},
    {"f6a80749-5ad7-400b-8519-39dc5dff2542", "Перечисления", "Перечисление", Group::TopLevel},
    {"631b75a0-29e2-11d6-a3c7-0050bae0a776", "Отчеты", "Отчет", Group::TopLevel},
    {"bf845118-327b-4682-b5c6-285d2a0eb296", "Обработки", "Обработка", Group::TopLevel},
    {"82a1b659-b220-4d94-a9bd-14d757b95a48", "Планы видов характеристик",
     "План видов характеристик", Group::TopLevel},
    {"238e7e88-3c5f-48b2-8a3b-81ebbecb20ed", "Планы счетов", "План счетов", Group::TopLevel},
    {"30b100d6-b29f-47ac-aec7-cb8ca8a54767", "Планы видов расчета", "План видов расчета",
     Group::TopLevel},
    {"13134201-f60b-11d5-a3c7-0050bae0a776", "Регистры сведений", "Регистр сведений",
     Group::TopLevel},
    {"b64d9a40-1642-11d6-a3c7-0050bae0a776", "Регистры накопления", "Регистр накопления",
     Group::TopLevel},
    {"2deed9b8-0056-4ffe-a473-c20a6c32a0bc", "Регистры бухгалтерии", "Регистр бухгалтерии",
     Group::TopLevel},
    {"f2de87a8-64e5-45eb-a22d-b3aedab050e7", "Регистры расчета", "Регистр расчета",
     Group::TopLevel},
    {"fcd3404e-1523-48ce-9bc0-ecdb822684a1", "Бизнес-процессы", "Бизнес-процесс", Group::TopLevel},
    {"3e63355c-1378-4953-be9b-1deb5fb6bec5", "Задачи", "Задача", Group::TopLevel},
    {"5274d9fc-9c3a-4a71-8f5e-a0db8ab23de5", "Внешние источники данных", "Внешний источник данных",
     Group::TopLevel},

    // Подветки «Документов».
    {"36a8e346-9aaa-4af9-bdbd-83be3c177977", "Нумераторы", "Нумератор", Group::DocumentsChild},
    {"bc587f20-35d9-11d6-a3c7-0050bae0a776", "Последовательности", "Последовательность",
     Group::DocumentsChild},
};

constexpr char kDocumentsGuid[] = "061d872a-5787-460e-95ac-ed74ea3a3e84";

QString fromLatin1(const char* value) {
    return QString::fromLatin1(value);
}

QStringList buildOrder(Group group) {
    QStringList order;
    for (const Definition& definition : kDefinitions) {
        if (definition.group == group) {
            order.append(fromLatin1(definition.guid));
        }
    }
    return order;
}

} // namespace

const QVector<CfCatalog::CategoryInfo>& CfCatalog::categories() {
    static const QVector<CategoryInfo> result = [] {
        QVector<CategoryInfo> list;
        list.reserve(static_cast<int>(sizeof(kDefinitions) / sizeof(kDefinitions[0])));
        for (const Definition& definition : kDefinitions) {
            list.append(CategoryInfo{fromLatin1(definition.guid),
                                     QString::fromUtf8(definition.title),
                                     QString::fromUtf8(definition.typeTitle)});
        }
        return list;
    }();
    return result;
}

const CfCatalog::CategoryInfo* CfCatalog::category(const QString& guid) {
    const QString normalized = guid.trimmed().toLower();
    if (normalized.isEmpty()) {
        return nullptr;
    }
    for (const CategoryInfo& info : categories()) {
        if (info.guid.toLower() == normalized) {
            return &info;
        }
    }
    return nullptr;
}

const QStringList& CfCatalog::commonOrder() {
    static const QStringList order = buildOrder(Group::Common);
    return order;
}

const QStringList& CfCatalog::topLevelOrder() {
    static const QStringList order = buildOrder(Group::TopLevel);
    return order;
}

bool CfCatalog::showsEmptyBranch(const QString& guid) {
    static const QSet<QString> guids = [] {
        QSet<QString> set;
        for (const Definition& definition : kDefinitions) {
            if (definition.group == Group::Common && definition.visible) {
                set.insert(fromLatin1(definition.guid));
            }
        }
        return set;
    }();
    return guids.contains(guid.trimmed().toLower());
}

const QStringList& CfCatalog::documentsChildOrder() {
    static const QStringList order = buildOrder(Group::DocumentsChild);
    return order;
}

bool CfCatalog::isCommon(const QString& guid) {
    static const QSet<QString> guids = [] {
        QSet<QString> set;
        for (const QString& value : commonOrder()) {
            set.insert(value);
        }
        return set;
    }();
    return guids.contains(guid.trimmed().toLower());
}

bool CfCatalog::isDocuments(const QString& guid) {
    return guid.trimmed().compare(fromLatin1(kDocumentsGuid), Qt::CaseInsensitive) == 0;
}
