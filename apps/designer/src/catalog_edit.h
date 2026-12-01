#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "v8/metadata/config_writer.h"

/// Правка существующего справочника из Конфигуратора (ADR-0038).
///
/// Обёртка над `v8::metadata::updateCatalog`, как `CatalogCreate` — над
/// `applyEmptyCatalog`: сама открывает `DatabaseEditor` и заменяет файл,
/// поэтому вызывать её можно только когда окно уже отпустило базу.
class CatalogEdit {
public:
    struct Request {
        /// Путь, открытый в Конфигураторе: файл `1Cv8.1CD` или папка базы.
        std::filesystem::path path;
        /// Текущее имя справочника.
        std::u16string object;
        /// Что менять; пустой `optional` — оставить как есть, пустая строка —
        /// очистить свойство.
        std::optional<std::u16string> name;
        std::optional<std::u16string> synonym;
        std::optional<std::u16string> comment;
        /// Представления и пояснение со страницы «Основные» (ADR-0039).
        std::optional<std::u16string> objectPresentation;
        std::optional<std::u16string> extendedObjectPresentation;
        std::optional<std::u16string> listPresentation;
        std::optional<std::u16string> extendedListPresentation;
        std::optional<std::u16string> explanation;
        /// Оставить `<файл>.bak-YYYYmmdd-HHMMSS` перед заменой файла.
        bool backup = true;
    };

    struct Report {
        std::filesystem::path databasePath;
        std::u16string uuid;
        std::u16string oldName;
        std::u16string name;
        std::u16string synonym;
        std::u16string comment;
        std::u16string objectPresentation;
        std::u16string extendedObjectPresentation;
        std::u16string listPresentation;
        std::u16string extendedListPresentation;
        std::u16string explanation;
        std::filesystem::path backupPath;
    };

    /// Проверяет имя теми же правилами, что и CLI, и пишет правку в
    /// применённую конфигурацию: текст объекта в `CONFIG` и `versions`.
    static bool update(const Request& request, Report* report, std::u16string* error);
};
