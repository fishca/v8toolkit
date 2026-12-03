#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace v8::form {

/// Создание новой управляемой формы в платформенной выгрузке конфигурации.
/// Форма добавляется в `<ChildObjects>` справочника, рядом создаются её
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

} // namespace v8::form
