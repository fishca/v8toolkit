#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace v8::form {

/// Владелец формы в выгрузке конфигурации: вид объекта, в котором создаётся
/// форма.  От вида зависят каталог выгрузки (`Catalogs/…` или `Documents/…`)
/// и тип реквизита «Объект» в `Form.xml` (`cfg:CatalogObject.*` или
/// `cfg:DocumentObject.*`).
enum class FormOwnerKind {
    Catalog,
    Document,
};

/// Создание новой управляемой формы в платформенной выгрузке конфигурации.
/// Форма добавляется в `<ChildObjects>` объекта, рядом создаются её
/// дескриптор `Forms/<Имя>.xml` и пустая `Forms/<Имя>/Ext/Form.xml`.
/// Это именно создание в выгрузке: в `.1CD` результат попадает штатной
/// загрузкой конфигурации (`LoadConfigFromFiles` + `UpdateDBCfg`).
struct FormDumpCreateResult {
    bool ok = false;
    std::string error;
    std::string formXmlPath;
};

bool createFormInDump(const std::filesystem::path& dumpRoot,
                      std::u16string_view catalogName,
                      std::u16string_view formName,
                      std::u16string_view synonym,
                      FormDumpCreateResult* result = nullptr);

/// То же для указанного вида владельца.  У формы документа нет
/// `<UseForFoldersAndItems>`: документ не делится на элементы и папки.
bool createFormInDump(const std::filesystem::path& dumpRoot, FormOwnerKind owner,
                      std::u16string_view objectName, std::u16string_view formName,
                      std::u16string_view synonym, FormDumpCreateResult* result = nullptr);

} // namespace v8::form
