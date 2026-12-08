#pragma once

#include <QByteArray>
#include <QList>
#include <QMimeData>
#include <QString>

#include <string>
#include <string_view>

#include "v8/form/form.h"
#include "v8/formdesign/form_document.h"

/// Небольшие общие helpers конструктора форм: drag-полезная нагрузка палитры
/// и преобразование UTF-16 модели в QString.  Заголовок без .cpp, чтобы не
/// плодить лишний объект ради двух inline-функций.
namespace v8::formdesign::ui {

inline constexpr char kElementMimeType[] = "application/x-v8-form-element";
/// Идентификатор элемента при перетаскивании строки дерева структуры.
inline constexpr char kElementIdMimeType[] = "application/x-v8-form-element-id";
/// Поддеревья формы в буфере обмена (JSON-массив, см. elementsToJson).
inline constexpr char kElementsMimeType[] = "application/x-v8-form-elements";

struct PaletteEntry {
    v8::form::ItemType type = v8::form::ItemType::Field;
    v8::form::FieldKind fieldKind = v8::form::FieldKind::Input;
    v8::formdesign::ButtonKind buttonKind = v8::formdesign::ButtonKind::Normal;
};

inline QString toQString(std::u16string_view text) {
    if (text.empty()) {
        return {};
    }
    return QString::fromUtf16(reinterpret_cast<const char16_t*>(text.data()),
                              static_cast<int>(text.size()));
}

inline std::u16string toStdU16(const QString& text) {
    const char16_t* data = reinterpret_cast<const char16_t*>(text.utf16());
    if (data == nullptr || text.isEmpty()) {
        return {};
    }
    return std::u16string(data, data + text.size());
}

inline QByteArray encodeEntry(const PaletteEntry& entry) {
    return QByteArray::number(static_cast<int>(entry.type)) + ';' +
           QByteArray::number(static_cast<int>(entry.fieldKind)) + ';' +
           QByteArray::number(static_cast<int>(entry.buttonKind));
}

inline bool decodeEntry(const QMimeData* mime, PaletteEntry* entry) {
    if (mime == nullptr || entry == nullptr || !mime->hasFormat(QLatin1String(kElementMimeType))) {
        return false;
    }
    const QList<QByteArray> parts = mime->data(QLatin1String(kElementMimeType)).split(';');
    if (parts.size() != 3) {
        return false;
    }
    bool okType = false;
    bool okField = false;
    bool okButton = false;
    const int type = parts[0].toInt(&okType);
    const int field = parts[1].toInt(&okField);
    const int button = parts[2].toInt(&okButton);
    if (!okType || !okField || !okButton) {
        return false;
    }
    entry->type = static_cast<v8::form::ItemType>(type);
    entry->fieldKind = static_cast<v8::form::FieldKind>(field);
    entry->buttonKind = static_cast<v8::formdesign::ButtonKind>(button);
    return true;
}

inline const char* kindIconName(const PaletteEntry& entry) {
    switch (entry.type) {
    case v8::form::ItemType::Group:
        return "group";
    case v8::form::ItemType::Button:
        return "command";
    case v8::form::ItemType::Table:
        return "form";
    case v8::form::ItemType::Column:
        return "column";
    case v8::form::ItemType::Decoration:
        return "picture";
    case v8::form::ItemType::Field:
        return "attribute";
    case v8::form::ItemType::Other:
    case v8::form::ItemType::Search:
    case v8::form::ItemType::AutoCommandBar:
        break;
    }
    return "attribute";
}

} // namespace v8::formdesign::ui
