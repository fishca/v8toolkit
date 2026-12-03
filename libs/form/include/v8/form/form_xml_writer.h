#pragma once

#include <filesystem>
#include <string>
#include <string_view>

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

struct FormItemCreate {
    /// `id` родительской группы/страницы; поле добавляется в её `<ChildItems>`.
    std::u16string parentId;
    std::u16string name;
    std::u16string title;
    std::u16string dataPath;
};

struct FormGroupCreate {
    std::u16string parentId;
    std::u16string name;
    std::u16string title;
    /// true — `<Group>Horizontal</Group>`, false — Vertical.
    bool horizontal = true;
};

struct FormButtonCreate {
    std::u16string parentId;
    std::u16string name;
    std::u16string title;
    /// Например, Form.StandardCommand.Write — команда должна существовать.
    std::u16string commandName;
    /// true — команда в AutoCommandBar: тип CommandBarButton, а не UsualButton.
    bool commandBarButton = false;
    /// Для AutoCommandBar: кнопка по умолчанию (жёлтая в 1С).
    bool defaultButton = false;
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

/// Добавляет `InputField` в `<ChildItems>` родительской группы/страницы.
/// `id` нового элемента подбирается как максимальный числовой id + 1.
bool addInputField(const std::filesystem::path& path,
                   const FormItemCreate& item,
                   FormSaveResult* result = nullptr);

/// Добавляет пустую `UsualGroup` с `<ChildItems>` в выбранную группу/страницу.
bool addUsualGroup(const std::filesystem::path& path,
                   const FormGroupCreate& group,
                   FormSaveResult* result = nullptr);

/// Добавляет обычную кнопку (`UsualButton`) со стандартной командой.
bool addUsualButton(const std::filesystem::path& path,
                    const FormButtonCreate& button,
                    FormSaveResult* result = nullptr);

/// Удаляет элемент формы по `id` (запасной вариант — `name`).
bool removeFormItem(const std::filesystem::path& path,
                    std::u16string_view id,
                    std::u16string_view name,
                    FormSaveResult* result = nullptr);

/// Переставляет элемент в родительском `<ChildItems>` на `offset` позиций
/// (обычно -1 — вверх, +1 — вниз).
bool moveFormItem(const std::filesystem::path& path,
                  std::u16string_view id,
                  std::u16string_view name,
                  int offset,
                  FormSaveResult* result = nullptr);

} // namespace v8::form
