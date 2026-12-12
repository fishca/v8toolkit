// Разбор записи шрифта `{7, <режим>, <флаги>, …}` — её пишут и элементы формы,
// и шрифты элементов стиля конфигурации, поэтому чтение вынесено из `form.cpp`:
// стиль-шрифт раскрывается тем же правилом (ADR-0232).

#include "form_fonts.h"

#include "v8/metadata/cf_text.h"
#include "v8/metadata/config_writer.h"

#include <cstddef>
#include <string>

namespace v8::form::detail {
namespace {

using metadata::cf::TextNode;

int toInt(std::int64_t value) {
    return static_cast<int>(value);
}

constexpr std::u16string_view kZeroGuid = u"00000000-0000-0000-0000-000000000000";

} // namespace

bool parseFontRecord(const TextNode& record, FontSpec* font) {
    if (font == nullptr || !record.isList() || record.children.size() < 2) {
        return false;
    }
    const TextNode* modeNode = record.child(1);
    if (modeNode == nullptr || !modeNode->isInteger()) {
        return false;
    }
    const int mode = toInt(modeNode->toInteger());
    if (mode == 3) {
        return false;
    }
    const auto value = [&record](std::size_t index) -> const TextNode* {
        return record.child(index);
    };
    FontSpec& spec = *font;
    spec = FontSpec();
    spec.defined = true;
    spec.styleItem = mode == 2;
    int flags = 0;
    std::size_t index = 2;
    if (const TextNode* flagsNode = value(index);
        flagsNode != nullptr && flagsNode->isInteger()) {
        flags = toInt(flagsNode->toInteger());
    }
    ++index;
    if (mode == 2) {
        // Ссылка на элемент стиля: `{-31}` — стандартный шрифт платформы,
        // `{0, <GUID>}` — элемент стиля конфигурации.  Имя второго знает
        // конфигурация, поэтому здесь остаётся GUID: `applyStyleNames`
        // переводит его в `style:<имя>`, как и ссылки на цвета.
        if (const TextNode* code = value(index); code != nullptr && code->isList()) {
            const TextNode* first = code->child(0);
            const TextNode* second = code->child(1);
            if (first != nullptr && first->isInteger()) {
                const int number = toInt(first->toInteger());
                const std::u16string name = v8::metadata::standardFontStyleName(number);
                if (!name.empty()) {
                    spec.styleRef = u"style:" + name;
                }
            }
            if (spec.styleRef.empty() && second != nullptr && second->isGuid()) {
                const std::u16string guid = second->normalizedGuid();
                if (!guid.empty() && guid != kZeroGuid) {
                    spec.styleRef = u"style-guid:" + guid;
                }
            }
        }
        ++index;
    } else if (mode == 1) {
        // Шрифт платформы с начертаниями: `{7,1,60,{-3},700,0,0,0,1,100}` у
        // надписи «Надпись расхождения» и `{7,1,62,{0},200,700,…}` у
        // `<Font ref="sys:DefaultGUIFont" height="20"/>` поля «Сумма оплаты» —
        // выгрузка в обоих случаях пишет `ref="sys:DefaultGUIFont"
        // kind="WindowsFont"`.  В корпусе 4849 форм других `sys:`-шрифтов нет,
        // поэтому вид ссылки фиксирован, а список `{…}` (там `-3` или `0`)
        // разбору не нужен: начертания читаются с того же места, что у режима 2
        // (ADR-0233).
        spec.styleRef = u"sys:DefaultGUIFont";
        ++index;
    }
    const auto takeString = [&]() -> std::u16string {
        const TextNode* node = value(index++);
        return node != nullptr && node->isString() ? node->scalar() : std::u16string();
    };
    const auto takeInteger = [&]() -> int {
        const TextNode* node = value(index++);
        return node != nullptr && node->isInteger() ? toInt(node->toInteger()) : 0;
    };
    if (mode == 0) {
        // Собственный шрифт пишет все поля подряд, независимо от битов.
        if (const TextNode* height = value(3); height != nullptr && height->isInteger()) {
            const int tenths = toInt(height->toInteger());
            if (tenths > 0) {
                spec.heightTenths = tenths;
            }
        }
        if (const TextNode* weightNode = value(7);
            weightNode != nullptr && weightNode->isInteger()) {
            spec.bold = toInt(weightNode->toInteger()) >= 600;
        }
        if (const TextNode* italic = value(8); italic != nullptr && italic->isInteger()) {
            spec.italic = toInt(italic->toInteger()) != 0;
        }
        if (const TextNode* underline = value(9);
            underline != nullptr && underline->isInteger()) {
            spec.underline = toInt(underline->toInteger()) != 0;
        }
        if (const TextNode* strikeout = value(10);
            strikeout != nullptr && strikeout->isInteger()) {
            spec.strikeout = toInt(strikeout->toInteger()) != 0;
        }
        if (const TextNode* face = value(16); face != nullptr && face->isString()) {
            spec.faceName = face->scalar();
        }
        spec.hasFlags = true;
        return true;
    }
    if ((flags & 1) != 0) {
        spec.faceName = takeString();
    }
    if ((flags & 2) != 0) {
        const int tenths = takeInteger();
        if (tenths > 0) {
            spec.heightTenths = tenths;
        }
    }
    if ((flags & 4) != 0) {
        spec.bold = takeInteger() >= 600;
    }
    if ((flags & 8) != 0) {
        spec.italic = takeInteger() != 0;
    }
    if ((flags & 16) != 0) {
        spec.underline = takeInteger() != 0;
    }
    if ((flags & 32) != 0) {
        spec.strikeout = takeInteger() != 0;
    }
    spec.hasFlags = (flags & (4 | 8 | 16 | 32)) != 0;
    return true;
}

int fontHeightTenths(std::u16string_view points) {
    int whole = 0;
    int frac = 0;
    bool digits = false;
    bool fraction = false;
    bool haveFrac = false;
    for (const char16_t ch : points) {
        if (ch == u'.' || ch == u',') {
            if (fraction) {
                break;
            }
            fraction = true;
            continue;
        }
        if (ch < u'0' || ch > u'9') {
            break;
        }
        digits = true;
        if (fraction) {
            // Одна цифра после запятой — десятые пункта; вторая отбрасывается.
            if (!haveFrac) {
                frac = static_cast<int>(ch - u'0');
                haveFrac = true;
            }
            continue;
        }
        whole = whole * 10 + static_cast<int>(ch - u'0');
        if (whole > 1000) {
            return -1;
        }
    }
    if (!digits) {
        return -1;
    }
    const int tenths = whole * 10 + frac;
    return tenths > 0 ? tenths : -1;
}

} // namespace v8::form::detail
