#include "v8/form/form_styles.h"

#include "v8/form/form.h"

#include "form_fonts.h"

#include "v8/base/string_utils.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/metadata/cf_text.h"
#include "v8/xml/document.h"
#include "v8/xml/node.h"

#include <algorithm>
#include <functional>

namespace v8::form {
namespace {

// Коллекции стилей конфигурации: «Стили» и «Элементы стиля».
constexpr char16_t kStylesGuid[] = u"3e5404af-6ef8-4c73-ad11-91bd2dfac4c8";
constexpr char16_t kStyleItemsGuid[] = u"58848766-36ea-4076-8800-e91eb49590d7";
// Коллекция «Общие картинки»: по её GUID двоичная форма ссылается на картинку.
constexpr char16_t kCommonPicturesGuid[] = u"7dcd43d9-aca5-4926-b549-1842e6a4e8cf";

constexpr char16_t kStyleGuidPrefix[] = u"style-guid:";
constexpr char16_t kStylePrefix[] = u"style:";
constexpr char16_t kCommonPicturePrefix[] = u"CommonPicture.";

bool equalsIgnoreCase(std::u16string_view left, std::u16string_view right) {
    return v8::base::equalsIgnoreCase(left, right);
}

// --- разбор XML элемента стиля и шрифта -----------------------------------

const xml::Node* elementChild(const xml::Node* parent, std::u16string_view localName) {
    if (parent == nullptr) {
        return nullptr;
    }
    for (const std::unique_ptr<xml::Node>& child : parent->children()) {
        if (child->kind() == xml::NodeKind::Element && child->localName() == localName) {
            return child.get();
        }
    }
    return nullptr;
}

/// Первый элемент с таким именем на любой глубине: у выгрузки разное число
/// обёрток (`MetaDataObject/StyleItem/Properties/…` в конфигураторе,
/// `StyleItem/Properties/…` в EDT).
const xml::Node* descendTo(const xml::Node* parent, std::u16string_view localName,
                           int depth = 0) {
    if (parent == nullptr || depth > 4) {
        return nullptr;
    }
    for (const std::unique_ptr<xml::Node>& child : parent->children()) {
        if (child->kind() != xml::NodeKind::Element) {
            continue;
        }
        if (child->localName() == localName) {
            return child.get();
        }
        if (const xml::Node* nested = descendTo(child.get(), localName, depth + 1)) {
            return nested;
        }
    }
    return nullptr;
}

bool flagAttribute(const xml::Node* node, std::u16string_view name) {
    if (node == nullptr) {
        return false;
    }
    const std::u16string value = node->attributeValue(name);
    return value == u"true" || value == u"1";
}

} // namespace

std::vector<std::pair<std::u16string, std::u16string>> styleNamesFromConfiguration(
    const v8::metadata::cf::Configuration& configuration) {
    std::vector<std::pair<std::u16string, std::u16string>> names;
    for (const char16_t* guid : {kStylesGuid, kStyleItemsGuid}) {
        const v8::metadata::cf::Category* category = configuration.category(guid);
        if (category == nullptr) {
            continue;
        }
        for (const v8::metadata::cf::Object& object : category->objects) {
            if (object.guid.empty() || object.name.empty()) {
                continue;
            }
            names.emplace_back(v8::metadata::cf::normalizeGuidText(object.guid),
                               object.name);
        }
    }
    return names;
}

void applyStyleNames(const std::vector<std::pair<std::u16string, std::u16string>>& names,
                     Form* form) {
    if (form == nullptr || names.empty()) {
        return;
    }
    const auto resolve = [&names](std::u16string_view token) {
        if (token.empty() || token.compare(0, 11, kStyleGuidPrefix) != 0) {
            return std::u16string(token);
        }
        const std::u16string_view guid = token.substr(11);
        for (const auto& entry : names) {
            if (equalsIgnoreCase(entry.first, guid)) {
                return std::u16string(kStylePrefix) + entry.second;
            }
        }
        return std::u16string(token);
    };
    const auto walk = [&resolve](auto&& self, std::vector<Item>* items) -> void {
        for (Item& item : *items) {
            item.backColor = resolve(item.backColor);
            item.textColor = resolve(item.textColor);
            // Шрифт двоичной формы ссылается на элемент стиля GUID-ом, как и
            // цвета: имя нужно, чтобы `resolveStyleFonts` нашёл его шрифт.
            if (item.font.styleRef.compare(0, 11, kStyleGuidPrefix) == 0) {
                item.font.styleRef = resolve(item.font.styleRef);
            }
            if (item.titleFont.styleRef.compare(0, 11, kStyleGuidPrefix) == 0) {
                item.titleFont.styleRef = resolve(item.titleFont.styleRef);
            }
            self(self, &item.children);
        }
    };
    walk(walk, &form->items);
}

std::vector<std::pair<std::u16string, std::u16string>> pictureNamesFromConfiguration(
    const v8::metadata::cf::Configuration& configuration) {
    std::vector<std::pair<std::u16string, std::u16string>> names;
    const v8::metadata::cf::Category* category = configuration.category(kCommonPicturesGuid);
    if (category == nullptr) {
        return names;
    }
    for (const v8::metadata::cf::Object& object : category->objects) {
        if (object.guid.empty() || object.name.empty()) {
            continue;
        }
        names.emplace_back(v8::metadata::cf::normalizeGuidText(object.guid), object.name);
    }
    return names;
}

void applyPictureNames(const std::vector<std::pair<std::u16string, std::u16string>>& names,
                       Form* form) {
    if (form == nullptr || names.empty()) {
        return;
    }
    const std::size_t prefixLength = std::char_traits<char16_t>::length(kCommonPicturePrefix);
    const auto resolve = [&](const std::u16string& token) {
        if (token.compare(0, prefixLength, kCommonPicturePrefix) != 0) {
            return token;
        }
        const std::u16string_view guid(token.begin() + prefixLength, token.end());
        for (const auto& entry : names) {
            if (equalsIgnoreCase(entry.first, guid)) {
                return std::u16string(kCommonPicturePrefix) + entry.second;
            }
        }
        return token;
    };
    const auto walk = [&resolve](auto&& self, std::vector<Item>* items) -> void {
        for (Item& item : *items) {
            if (!item.picture.empty()) {
                item.picture = resolve(item.picture);
            }
            self(self, &item.children);
        }
    };
    walk(walk, &form->items);
}

/// Стандартные пиктограммы платформы, встреченные в формах.  Таблица нарочно
/// короткая: номер без имени остаётся числом (`StdPicture#-13`) и рисуется
/// значком команды, а не выдуманной картинкой.  «-13» — принтер: им подписано
/// подменю «Печать» формы авансового отчёта в базе УТ.
std::u16string standardPictureName(int number) {
    if (number == -13 || number == 13) {
        return u"Print";
    }
    return {};
}

bool parseStyleItemFontXml(std::u16string_view xml, std::u16string* name, FontSpec* font) {
    if (name == nullptr || font == nullptr || xml.empty()) {
        return false;
    }
    name->clear();
    *font = FontSpec();
    const std::optional<xml::XmlDocument> document = xml::XmlDocument::parse(xml);
    if (!document.has_value()) {
        return false;
    }
    const xml::Node* item = descendTo(&document->root(), u"StyleItem");
    if (item == nullptr) {
        return false;
    }
    const xml::Node* properties = elementChild(item, u"Properties");
    if (properties == nullptr) {
        return false;
    }
    if (const xml::Node* nameNode = elementChild(properties, u"Name")) {
        *name = nameNode->textContent();
    }
    if (name->empty()) {
        return false;
    }
    // Вид значения: шрифт — единственный, который нам нужен.  У цвета в этом
    // же теге стоит `Color`.
    if (const xml::Node* type = elementChild(properties, u"Type")) {
        if (type->textContent() != u"Font") {
            return false;
        }
    }
    const xml::Node* value = elementChild(properties, u"Value");
    if (value == nullptr) {
        return false;
    }
    font->defined = true;
    font->styleRef = value->attributeValue(u"ref");
    font->styleItem = value->attributeValue(u"kind") == u"StyleItem";
    font->faceName = value->attributeValue(u"faceName");
    // `height` элемента стиля платформа пишет в пунктах (`height="11"` у
    // «Увеличенного полужирного шрифта БЭД»), а `FontSpec` хранит десятые
    // пункта — как и двоичная запись, где тот же шрифт записан 110-ю (ADR-0232).
    const std::u16string height = value->attributeValue(u"height");
    if (!height.empty()) {
        const int tenths = detail::fontHeightTenths(height);
        if (tenths > 0) {
            font->heightTenths = tenths;
        }
    }
    font->bold = flagAttribute(value, u"bold");
    font->italic = flagAttribute(value, u"italic");
    font->underline = flagAttribute(value, u"underline");
    font->strikeout = flagAttribute(value, u"strikeout");
    font->hasFlags = value->hasAttribute(u"bold") || value->hasAttribute(u"italic") ||
                     value->hasAttribute(u"underline") || value->hasAttribute(u"strikeout");
    return true;
}

void resolveStyleFonts(const std::vector<std::pair<std::u16string, FontSpec>>& fonts,
                       Form* form) {
    if (form == nullptr || fonts.empty()) {
        return;
    }
    const auto lookup = [&fonts](std::u16string_view name) -> const FontSpec* {
        for (const auto& entry : fonts) {
            if (equalsIgnoreCase(entry.first, name)) {
                return &entry.second;
            }
        }
        return nullptr;
    };
    // Цепочка `style:А` → `style:Б` → стандартный шрифт платформы: платформа
    // разрешает ссылки до конкретного шрифта, а начертания по дороге
    // уточняются.  Обрыв цепочки (стандартный шрифт `NormalTextFont`) —
    // нормальный конец: семейство и размер тогда берёт тема просмотрщика.
    const std::function<FontSpec(const FontSpec&, int)> resolve =
        [&](const FontSpec& spec, int depth) -> FontSpec {
        FontSpec result = spec;
        result.styleRef.clear();
        if (depth > 8 || spec.styleRef.empty()) {
            return result;
        }
        std::u16string_view name = spec.styleRef;
        if (name.compare(0, 6, kStylePrefix) == 0) {
            name = name.substr(6);
        } else if (name.compare(0, 11, kStyleGuidPrefix) == 0) {
            // Шрифт из двоичной формы ссылается на элемент стиля GUID-ом:
            // `applyStyleNames` и раскладка ищут одну и ту же запись, поэтому
            // префикс снимается так же, как у имени (ADR-0232).
            name = name.substr(11);
        }
        const FontSpec* base = lookup(name);
        if (base == nullptr) {
            return result;
        }
        FontSpec inherited = resolve(*base, depth + 1);
        if (!spec.faceName.empty()) {
            inherited.faceName = spec.faceName;
        }
        if (spec.heightTenths > 0) {
            inherited.heightTenths = spec.heightTenths;
        }
        if (spec.hasFlags) {
            inherited.bold = spec.bold;
            inherited.italic = spec.italic;
            inherited.underline = spec.underline;
            inherited.strikeout = spec.strikeout;
        }
        inherited.hasFlags = true;
        inherited.defined = true;
        return inherited;
    };
    const auto walk = [&](auto&& self, std::vector<Item>* items) -> void {
        for (Item& item : *items) {
            if (item.font.defined) {
                item.font = resolve(item.font, 0);
            }
            self(self, &item.children);
        }
    };
    walk(walk, &form->items);
}

namespace {

/// Запись шрифта в тексте элемента стиля: первая `{7,…}`, которая читается
/// как шрифт.  Текст элемента — `{1,{3,1,{"#",<GUID>,"<вид>",<значение>},…}}`,
/// и значение (`{7,2,62,{-32},110,700,…}`) лежит внутри.
bool findFontRecord(const v8::metadata::cf::TextNode& node, int depth, FontSpec* font) {
    if (depth > 8) {
        return false;
    }
    if (node.isList()) {
        const v8::metadata::cf::TextNode* marker = node.child(0);
        if (marker != nullptr && marker->isInteger()) {
            const std::int64_t code = marker->toInteger();
            if (code == 7 && detail::parseFontRecord(node, font)) {
                return true;
            }
        }
    }
    for (const v8::metadata::cf::TextNode& child : node.children) {
        if (child.isList() && findFontRecord(child, depth + 1, font)) {
            return true;
        }
    }
    return false;
}

} // namespace

std::vector<std::pair<std::u16string, FontSpec>> styleFontsFromConfiguration(
    const v8::metadata::cf::Configuration& configuration,
    const v8::metadata::cf::Reader& reader) {
    std::vector<std::pair<std::u16string, FontSpec>> fonts;
    for (const char16_t* categoryGuid : {kStylesGuid, kStyleItemsGuid}) {
        const v8::metadata::cf::Category* category = configuration.category(categoryGuid);
        if (category == nullptr) {
            continue;
        }
        for (const v8::metadata::cf::Object& object : category->objects) {
            if (object.name.empty()) {
                continue;
            }
            std::u16string text;
            if (!reader.readObjectText(object, &text) || text.empty()) {
                continue;
            }
            v8::metadata::cf::TextNode root;
            if (!v8::metadata::cf::parseText(text, root, nullptr)) {
                continue;
            }
            FontSpec font;
            if (!findFontRecord(root, 0, &font)) {
                continue;
            }
            // Ключи — имя и GUID: `resolveStyleFonts` ищет запись до и после
            // `applyStyleNames` (ADR-0232).
            if (!object.guid.empty()) {
                fonts.emplace_back(v8::metadata::cf::normalizeGuidText(object.guid), font);
            }
            fonts.emplace_back(object.name, font);
        }
    }
    return fonts;
}

} // namespace v8::form
