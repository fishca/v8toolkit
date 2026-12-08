#include "v8/form/form_styles.h"

#include "v8/form/form.h"

#include "v8/base/string_utils.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/metadata/cf_text.h"

#include <algorithm>

namespace v8::form {
namespace {

// Коллекции стилей конфигурации: «Стили» и «Элементы стиля».
constexpr char16_t kStylesGuid[] = u"3e5404af-6ef8-4c73-ad11-91bd2dfac4c8";
constexpr char16_t kStyleItemsGuid[] = u"58848766-36ea-4076-8800-e91eb49590d7";

constexpr char16_t kStyleGuidPrefix[] = u"style-guid:";

bool equalsIgnoreCase(std::u16string_view left, std::u16string_view right) {
    return v8::base::equalsIgnoreCase(left, right);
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
                return std::u16string(u"style:") + entry.second;
            }
        }
        return std::u16string(token);
    };
    const auto walk = [&resolve](auto&& self, std::vector<Item>* items) -> void {
        for (Item& item : *items) {
            item.backColor = resolve(item.backColor);
            item.textColor = resolve(item.textColor);
            self(self, &item.children);
        }
    };
    walk(walk, &form->items);
}

} // namespace v8::form
