#include "form_layout.h"

#include <algorithm>

namespace v8::formui::layout {

namespace {

int unitsToPx(int units, int minimum, int maximum) {
    return std::clamp(units * kUnitPx, minimum, maximum);
}

} // namespace

bool stretchesHorizontally(const v8::form::Item& item) {
    return item.hasHorizontalStretch && item.horizontalStretch;
}

bool stretchesVertically(const v8::form::Item& item) {
    if (item.hasVerticalStretch) {
        return item.verticalStretch;
    }
    // Таблица без явного тега заполняет высоту страницы — платформенное
    // умолчание (в выгрузках 1С `<VerticalStretch>false</VerticalStretch>` у
    // таблиц почти не встречается, а таблица всегда занимает страницу).
    return item.type == v8::form::ItemType::Table;
}

bool growsVertically(const v8::form::Item& item) {
    if (verticalWeight(item) > 0) {
        return true;
    }
    for (const v8::form::Item& child : item.children) {
        if (growsVertically(child)) {
            return true;
        }
    }
    return false;
}

int horizontalWeight(const v8::form::Item& item) {
    if (!stretchesHorizontally(item)) {
        return 0;
    }
    return item.widthUnits > 0 ? std::clamp(item.widthUnits, 1, 200) : 1;
}

int verticalWeight(const v8::form::Item& item) {
    if (!stretchesVertically(item)) {
        return 0;
    }
    return item.heightUnits > 0 ? std::clamp(item.heightUnits, 1, 200) : 1;
}

int fixedWidth(const v8::form::Item& item) {
    if (stretchesHorizontally(item) || item.widthUnits <= 0) {
        return -1;
    }
    // Нижняя граница — читаемая подпись/поле, верхняя — защита от значений,
    // которыми 1С описывает очень широкие табличные реквизиты.
    return unitsToPx(item.widthUnits, 40, 800);
}

int fixedHeight(const v8::form::Item& item) {
    if (stretchesVertically(item) || item.heightUnits <= 0) {
        return -1;
    }
    return unitsToPx(item.heightUnits, 20, 900);
}

} // namespace v8::formui::layout
