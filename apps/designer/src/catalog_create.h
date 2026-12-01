#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include "v8/metadata/config_writer.h"

/// Запись нового справочника в файловую базу 1CD из Конфигуратора (ADR-0032).
///
/// Обёртка над `v8::metadata::applyEmptyCatalog`: сама открывает
/// `DatabaseEditor` и заменяет файл, поэтому вызывать её можно только когда
/// окно уже отпустило базу — Reader держит файл открытым на чтение, а правка
/// заменяет целевой файл целиком (ADR-0024).
class CatalogCreate {
public:
    struct Request {
        /// Путь, открытый в Конфигураторе: файл `1Cv8.1CD` или папка файловой
        /// базы 1С — папка разрешается в файл.
        std::filesystem::path path;
        std::u16string name;
        /// Оставить `<файл>.bak-YYYYmmdd-HHMMSS` перед заменой файла; по
        /// умолчанию включено, как у `v8tool 1cd addcatalog`.
        bool backup = true;
    };

    struct Report {
        /// Файл базы, в который писали: папка уже разрешена в `1Cv8.1CD`.
        std::filesystem::path databasePath;
        /// UUID объекта — он же имя файла объекта в `CONFIG`.
        std::u16string uuid;
        /// Созданная таблица (`_ReferenceNN`) и её номер в `DBNames`.
        std::u16string tableName;
        std::uint32_t tableNumber = 0;
        /// Сколько производных кэшей `PARAMS` удалено, чтобы платформа
        /// пересобрала их сама (ADR-0031).
        std::size_t cachesReset = 0;
        /// База была пустой (без конфигурации), и первая конфигурация создана
        /// этой записью (ADR-0033).
        bool configurationCreated = false;
        /// Созданная резервная копия; пусто, если её не запрашивали.
        std::filesystem::path backupPath;
    };

    /// Файл `.1CD` за открытым путём: файл возвращается как есть, папка
    /// файловой базы разрешается в `1Cv8.1CD`.  Пусто, если путь — не
    /// файловая база (например контейнер `.cf`): в него мы не пишем.
    static std::filesystem::path databasePath(const std::filesystem::path& path);

    /// Создаёт справочник без реквизитов, табличных частей, команд и форм:
    /// объект в применённой конфигурации (`CONFIG`), таблица `_ReferenceNN`,
    /// `DBSCHEMA`/`CURRENTSCHEMA` и `DBNames`.  Имя проверяется по тем же
    /// правилам, что и в `v8tool 1cd addcatalog`, ошибка — в `error`.
    static bool create(const Request& request, Report* report, std::u16string* error);
};
