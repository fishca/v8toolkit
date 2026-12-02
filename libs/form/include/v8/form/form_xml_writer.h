#pragma once

#include <filesystem>
#include <string>

namespace v8::form {

/// Правка свойств одного элемента управляемой формы в XML-выгрузке.
/// Поля адресуются по `id`, а при его отсутствии — по `name`; меняются только
/// переданные значения, остальной XML сохраняется байт в байт (lossless).
struct FormItemEdit {
    std::u16string id;
    std::u16string name;
    std::u16string title;
    bool visible = true;
    /// Размеры в единицах формы; <= 0 — «Авто» (узел удаляется).
    int width = -1;
    int height = -1;
    /// Что именно менять: CLI может править только заголовок, не трогая
    /// видимость и размеры (у UI все четыре флага включены).
    bool updateTitle = true;
    bool updateVisible = true;
    bool updateWidth = true;
    bool updateHeight = true;
};

struct FormSaveResult {
    bool ok = false;
    /// Текст ошибки в UTF-8 (для UI и логов).
    std::string error;
    /// Путь резервной копии в UTF-8, если она создана.
    std::string backup;
};

/// Записывает `Title`, `Visible`, `Width`, `Height` выбранного элемента в
/// `Form.xml`.  Перед записью создаётся копия `Form.xml.bak-YYYYmmdd-HHMMSS`.
bool saveFormItemProperties(const std::filesystem::path& path,
                            const FormItemEdit& edit,
                            FormSaveResult* result = nullptr);

} // namespace v8::form
