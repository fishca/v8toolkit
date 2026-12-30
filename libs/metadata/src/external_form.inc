// Editing of managed form payloads for external objects.  Included at the end
// of external_object.cpp, inside namespace v8::metadata::cf.
//
// An external form is the `<formUuid>.0` element of the object container.  Its
// payload is the same binary 8.3.27 managed-form record that database forms
// use, so the layout rules, templates and rejections are those measured in
// config_writer.cpp (ADR-0177..ADR-0198): the header is root.child(1), the
// form module text is root.child(2), form attributes are root.child(3) and
// form commands are root.child(5).  Unlike a database form there is no
// separate module row and no DatabaseEditor: every operation parses the
// payload into a TextNode tree, patches it and writes the element back through
// saveDocument(), leaving every untouched node as it was.

namespace {

// ---------------------------------------------------------------------------
// Tree helpers shared with the database form writer.  They are duplicated
// here because the database versions are private to config_writer.cpp, while
// this file only sees the translation unit of external_object.cpp.
// ---------------------------------------------------------------------------

bool isItemList(const TextNode& node) {
    if (!node.isList() || node.children.size() < 2) {
        return false;
    }
    const TextNode& code = node.children[0];
    const TextNode& ref = node.children[1];
    return code.isInteger() && ref.isList() && ref.children.size() >= 2 &&
           ref.children[0].isInteger() && ref.children[1].isGuid();
}

constexpr std::size_t kNoFormItemName = static_cast<std::size_t>(-1);

bool isFormNameServiceToken(std::u16string_view value) {
    constexpr std::u16string_view kTokens[] = {
        u"Pattern", u"S", u"#", u"B", u"N", u"D",
        u"U",       u"G", u"L", u"T", u"F", u"P",
    };
    for (const std::u16string_view token : kTokens) {
        if (value == token) {
            return true;
        }
    }
    return false;
}

/// Index of the element name: the first identifier scalar from field 2 on.
/// Platform-written records insert a property block before the field/group kind
/// (the name then sits at field 7 instead of the template's 6; buttons at 6
/// instead of 5), while every offset from the kind onwards stays relative to
/// the name.  The rule matches `v8::form::parseForm`'s `findName`.
std::size_t formItemNameIndex(const TextNode& item) {
    for (std::size_t i = 2; i < item.children.size(); ++i) {
        const TextNode& child = item.children[i];
        if (!child.isScalar() || child.isEmpty()) {
            continue;
        }
        const std::u16string& value = child.value;
        if (value.empty()) {
            continue;
        }
        const char16_t first = value[0];
        if ((first >= u'0' && first <= u'9') || first == u'-') {
            continue;
        }
        if (child.isGuid() || isFormNameServiceToken(value)) {
            continue;
        }
        return i;
    }
    return kNoFormItemName;
}

/// Integer immediately before the name: the field kind (2 — input field, …) or
/// the group kind (3 — pages, 4 — page, 5 — usual group, 6 — button group,
/// 9 — command bar); -1 when the record is shorter or the value is not an int.
int formItemKindBeforeName(const TextNode& item) {
    const std::size_t nameIndex = formItemNameIndex(item);
    if (nameIndex == kNoFormItemName || nameIndex == 0 ||
        nameIndex - 1 >= item.children.size() || !item.children[nameIndex - 1].isInteger()) {
        return -1;
    }
    return static_cast<int>(item.children[nameIndex - 1].toInteger());
}

/// Name of a form element (see formItemNameIndex); empty when the record has
/// no identifier scalar.
std::u16string formItemNameText(const TextNode& item) {
    const std::size_t index = formItemNameIndex(item);
    if (index == kNoFormItemName || index >= item.children.size()) {
        return {};
    }
    return item.children[index].scalar();
}

/// Finds an element by name over the whole header.
TextNode* findFormItemNode(TextNode& node, std::u16string_view name) {
    if (isItemList(node) && formItemNameText(node) == name) {
        return &node;
    }
    for (TextNode& child : node.children) {
        if (!child.isList()) {
            continue;
        }
        if (TextNode* found = findFormItemNode(child, name)) {
            return found;
        }
    }
    return nullptr;
}

TextNode* findFormLayoutNode(TextNode& item, std::u16string_view code) {
    for (TextNode& child : item.children) {
        if (!child.isList() || child.children.empty()) {
            continue;
        }
        if (child.children[0].scalar() == code) {
            return &child;
        }
    }
    return nullptr;
}

bool isLocalizedRecordNode(const TextNode& node) {
    return node.isList() && node.children.size() >= 2 && node.children[0].isInteger() &&
           (node.children[1].scalar() == u"0" || node.children[1].scalar() == u"1");
}

void setLocalizedText(TextNode& item, std::size_t index, const std::u16string& value) {
    if (index >= item.children.size()) {
        return;
    }
    TextNode localized{TextNode::Kind::List, {}, {}};
    if (value.empty()) {
        localized.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
        localized.children.push_back(TextNode{TextNode::Kind::Value, u"0", {}});
    } else {
        localized.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
        localized.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
        TextNode pair{TextNode::Kind::List, {}, {}};
        pair.children.push_back(TextNode{TextNode::Kind::String, u"ru", {}});
        pair.children.push_back(TextNode{TextNode::Kind::String, value, {}});
        localized.children.push_back(std::move(pair));
    }
    item.children[index] = std::move(localized);
}

bool setIntegerChild(TextNode& item, std::size_t index, int value) {
    if (index >= item.children.size()) {
        return false;
    }
    item.children[index] = TextNode{
        TextNode::Kind::Value,
        numberText(static_cast<std::uint64_t>(value < 0 ? 0 : value)), {}};
    return true;
}

std::u16string signedNumberText(std::int64_t value) {
    if (value < 0) {
        return u"-" + numberText(static_cast<std::uint64_t>(-value));
    }
    return numberText(static_cast<std::uint64_t>(value));
}

TextNode integerNode(std::int64_t value) {
    return TextNode{TextNode::Kind::Value, signedNumberText(value), {}};
}

/// Title of a group, page, decoration or button: localized string
/// `{1,1,{"ru","текст"}}` or empty `{1,0}`.
TextNode formItemTitle(const std::u16string& title) {
    TextNode node{TextNode::Kind::List, {}, {}};
    node.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
    if (title.empty()) {
        node.children.push_back(TextNode{TextNode::Kind::Value, u"0", {}});
        return node;
    }
    node.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
    TextNode pair{TextNode::Kind::List, {}, {}};
    pair.children.push_back(TextNode{TextNode::Kind::String, u"ru", {}});
    pair.children.push_back(TextNode{TextNode::Kind::String, title, {}});
    node.children.push_back(std::move(pair));
    return node;
}

// ---------------------------------------------------------------------------
// Group, page and container properties (ADR-0184..ADR-0190).  Value -1 means
// "do not touch".
// ---------------------------------------------------------------------------

struct FormGroupLayout {
    int orientation = -1;
    int behavior = -1;
    int representation = -1;
    int showTitle = -1;
    int collapsed = -1;
    int horizontalSpacing = -1;
    int verticalSpacing = -1;
    int horizontalAlign = -1;
    int verticalAlign = -1;
    int throughAlign = -1;
    int showLeftMargin = -1;
    int childItemsWidth = -1;
    int controlRepresentation = -1;
    int childrenAlign = -1;
    bool writeBackColor = false;
    std::u16string backColor;
    bool writeCollapsedTitle = false;
    std::u16string collapsedTitle;
    bool writeFormat = false;
    std::u16string format;
    int currentRowUse = -1;
    bool writeTitleDataPath = false;
    std::u16string titleDataPathCode;
};

struct FormGroupRecord {
    int enabled = -1;
    int readOnly = -1;
    int width = -1;
    int height = -1;
    int horizontalStretch = -1;
    int verticalStretch = -1;
    int visible = -1;
    int toolTipRepresentation = -1;
    int groupHorizontalAlign = -1;
    int groupVerticalAlign = -1;
    bool writeTitleTextColor = false;
    std::u16string titleTextColor;
    v8::metadata::FormFontSpec titleFont;
    bool writeShortcut = false;
    std::u16string shortcut;
};

/// Colour in a form record: `{3, mode, {value}}`.  Mode 4 is "not set",
/// mode 0 is an absolute `#RRGGBB` packed as R + G*256 + B*65536; `auto` and
/// the empty string clear the value (ADR-0185).
bool formColorNode(const std::u16string& text, TextNode* out, std::u16string* error) {
    const std::u16string value = v8::base::trim(text);
    TextNode node{TextNode::Kind::List, {}, {}};
    node.children.push_back(TextNode{TextNode::Kind::Value, u"3", {}});
    TextNode payload{TextNode::Kind::List, {}, {}};
    if (value.empty() || value == u"auto" || value == u"Auto" || value == u"авто") {
        node.children.push_back(TextNode{TextNode::Kind::Value, u"4", {}});
        payload.children.push_back(TextNode{TextNode::Kind::Value, u"0", {}});
        node.children.push_back(std::move(payload));
        *out = std::move(node);
        return true;
    }
    if (value.size() == 7 && value[0] == u'#') {
        std::uint32_t packed = 0;
        int shift = 0;
        for (std::size_t i = 1; i < 7; i += 2) {
            int component = 0;
            for (std::size_t k = 0; k < 2; ++k) {
                const char16_t ch = value[i + k];
                int digit = -1;
                if (ch >= u'0' && ch <= u'9') {
                    digit = ch - u'0';
                } else if (ch >= u'a' && ch <= u'f') {
                    digit = ch - u'a' + 10;
                } else if (ch >= u'A' && ch <= u'F') {
                    digit = ch - u'A' + 10;
                }
                if (digit < 0) {
                    setError(error, u"Цвет «" + value + u"» не разобран: ожидается #RRGGBB");
                    return false;
                }
                component = component * 16 + digit;
            }
            packed |= static_cast<std::uint32_t>(component) << shift;
            shift += 8;
        }
        node.children.push_back(TextNode{TextNode::Kind::Value, u"0", {}});
        payload.children.push_back(
            TextNode{TextNode::Kind::Value, numberText(packed), {}});
        node.children.push_back(std::move(payload));
        *out = std::move(node);
        return true;
    }
    setError(error, u"Цвет «" + value +
                        u"» не записывается: поддержаны только #RRGGBB и auto");
    return false;
}

/// Font in a form record: `{7, mode, ...}` (ADR-0186).
bool formFontNode(const v8::metadata::FormFontSpec& spec, TextNode* out,
                  std::u16string* error) {
    if (spec.scale < 10 || spec.scale > 1000) {
        setError(error, u"Масштаб шрифта: ожидается 10..1000 процентов");
        return false;
    }
    TextNode node{TextNode::Kind::List, {}, {}};
    node.children.push_back(integerNode(7));
    const bool flagsSpecified =
        spec.hasFlags || spec.bold || spec.italic || spec.underline || spec.strikeout;
    if (spec.styleRef.empty() && spec.faceName.empty() && spec.heightTenths <= 0 &&
        !flagsSpecified) {
        node.children.push_back(integerNode(3));
        node.children.push_back(integerNode(0));
        node.children.push_back(integerNode(1));
        node.children.push_back(integerNode(spec.scale));
        *out = std::move(node);
        return true;
    }
    if (spec.heightTenths < 0) {
        setError(error, u"Кегль шрифта не может быть отрицательным");
        return false;
    }
    int flags = 0;
    if (!spec.faceName.empty()) {
        flags |= 1;
    }
    if (spec.heightTenths > 0) {
        flags |= 2;
    }
    if (flagsSpecified) {
        flags |= 4 | 8 | 16 | 32;
    }
    if (spec.scale != 100) {
        flags |= 512;
    }
    if (!spec.styleRef.empty()) {
        std::u16string name = spec.styleRef;
        if (name.size() > 6 && v8::base::equalsIgnoreCase(name.substr(0, 6), u"style:")) {
            name = name.substr(6);
        }
        name = v8::base::trim(name);
        const std::optional<int> code = v8::metadata::standardFontStyleCode(name);
        if (!code.has_value()) {
            setError(error, u"Шрифт «" + spec.styleRef +
                                u"» не записывается: номер элемента стиля конфигурации в "
                                u"записи не измерен, поддержаны стандартные NormalTextFont, "
                                u"SmallTextFont, LargeTextFont, ExtraLargeTextFont и TextFont");
            return false;
        }
        node.children.push_back(integerNode(2));
        node.children.push_back(integerNode(flags));
        TextNode codeNode{TextNode::Kind::List, {}, {}};
        codeNode.children.push_back(integerNode(*code));
        node.children.push_back(std::move(codeNode));
        if ((flags & 1) != 0) {
            node.children.push_back(TextNode{TextNode::Kind::String, spec.faceName, {}});
        }
        if ((flags & 2) != 0) {
            node.children.push_back(integerNode(spec.heightTenths));
        }
        if ((flags & 4) != 0) {
            node.children.push_back(integerNode(spec.bold ? 700 : 400));
        }
        if ((flags & 8) != 0) {
            node.children.push_back(integerNode(spec.italic ? 1 : 0));
        }
        if ((flags & 16) != 0) {
            node.children.push_back(integerNode(spec.underline ? 1 : 0));
        }
        if ((flags & 32) != 0) {
            node.children.push_back(integerNode(spec.strikeout ? 1 : 0));
        }
        node.children.push_back(integerNode(1));
        node.children.push_back(integerNode(spec.scale));
        *out = std::move(node);
        return true;
    }
    node.children.push_back(integerNode(0));
    node.children.push_back(integerNode(flags));
    node.children.push_back(integerNode(spec.heightTenths));
    node.children.push_back(integerNode(0));
    node.children.push_back(integerNode(0));
    node.children.push_back(integerNode(0));
    node.children.push_back(integerNode(spec.bold ? 700 : 400));
    node.children.push_back(integerNode(spec.italic ? 1 : 0));
    node.children.push_back(integerNode(spec.underline ? 1 : 0));
    node.children.push_back(integerNode(spec.strikeout ? 1 : 0));
    for (int i = 0; i < 5; ++i) {
        node.children.push_back(integerNode(0));
    }
    node.children.push_back(TextNode{TextNode::Kind::String, spec.faceName, {}});
    node.children.push_back(integerNode(1));
    node.children.push_back(integerNode(spec.scale));
    *out = std::move(node);
    return true;
}

bool shortcutKeyCode(const std::u16string& name, int* out) {
    if (name.size() == 1) {
        const char16_t ch = name[0];
        if (ch >= u'A' && ch <= u'Z') {
            *out = 65 + (ch - u'A');
            return true;
        }
        if (ch >= u'a' && ch <= u'z') {
            *out = 65 + (ch - u'a');
            return true;
        }
        if (ch >= u'0' && ch <= u'9') {
            *out = 48 + (ch - u'0');
            return true;
        }
    }
    if ((name[0] == u'F' || name[0] == u'f') && name.size() > 1) {
        int number = 0;
        bool digitsOnly = true;
        for (std::size_t i = 1; i < name.size(); ++i) {
            if (name[i] < u'0' || name[i] > u'9') {
                digitsOnly = false;
                break;
            }
            number = number * 10 + (name[i] - u'0');
        }
        if (digitsOnly && number >= 1 && number <= 24) {
            *out = 111 + number;
            return true;
        }
    }
    const std::pair<std::u16string_view, int> named[] = {
        {u"Enter", 13}, {u"Return", 13}, {u"Space", 32}, {u"Esc", 27},
        {u"Escape", 27}, {u"Tab", 9},    {u"Home", 36},  {u"End", 35},
        {u"Left", 37},   {u"Up", 38},    {u"Right", 39}, {u"Down", 40},
    };
    for (const auto& [keyName, code] : named) {
        if (v8::base::equalsIgnoreCase(name, keyName)) {
            *out = code;
            return true;
        }
    }
    return false;
}

/// Shortcut in a form record: `{0, key, modifiers}`; bit 8 — Ctrl, 4 — Shift,
/// 16 — Alt (ADR-0186).
bool formShortcutNode(const std::u16string& text, TextNode* out, std::u16string* error) {
    const std::u16string value = v8::base::trim(text);
    TextNode node{TextNode::Kind::List, {}, {}};
    node.children.push_back(integerNode(0));
    if (value.empty() || v8::base::equalsIgnoreCase(value, u"none") ||
        v8::base::equalsIgnoreCase(value, u"нет")) {
        node.children.push_back(integerNode(0));
        node.children.push_back(integerNode(0));
        *out = std::move(node);
        return true;
    }
    std::vector<std::u16string> parts;
    std::size_t start = 0;
    while (true) {
        const std::size_t plus = value.find(u'+', start);
        parts.push_back(v8::base::trim(value.substr(
            start, plus == std::u16string::npos ? std::u16string::npos : plus - start)));
        if (plus == std::u16string::npos) {
            break;
        }
        start = plus + 1;
    }
    if (parts.back().empty()) {
        setError(error, u"Сочетание клавиш «" + value + u"» не разобрано: нет клавиши");
        return false;
    }
    int modifiers = 0;
    for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
        if (v8::base::equalsIgnoreCase(parts[i], u"Ctrl")) {
            modifiers |= 8;
        } else if (v8::base::equalsIgnoreCase(parts[i], u"Shift")) {
            modifiers |= 4;
        } else if (v8::base::equalsIgnoreCase(parts[i], u"Alt")) {
            modifiers |= 16;
        } else {
            setError(error, u"Сочетание клавиш «" + value + u"» не разобрано: модификатор «" +
                                parts[i] + u"» неизвестен (поддержаны Ctrl, Shift и Alt)");
            return false;
        }
    }
    int key = 0;
    if (!shortcutKeyCode(parts.back(), &key)) {
        setError(error, u"Сочетание клавиш «" + value + u"» не разобрано: клавиша «" +
                            parts.back() +
                            u"» неизвестна (буквы, цифры, F1..F24, Enter, Esc, Tab, "
                            u"Space, Home, End, Left, Up, Right, Down)");
        return false;
    }
    node.children.push_back(integerNode(key));
    node.children.push_back(integerNode(modifiers));
    *out = std::move(node);
    return true;
}

void setTitleDataPathChild(TextNode& layout, const std::u16string& code) {
    if (layout.children.size() <= 5) {
        return;
    }
    TextNode path{TextNode::Kind::List, {}, {}};
    if (code.empty()) {
        path.children.push_back(integerNode(0));
        layout.children[5] = std::move(path);
        return;
    }
    path.children.push_back(integerNode(2));
    TextNode source{TextNode::Kind::List, {}, {}};
    source.children.push_back(integerNode(1));
    path.children.push_back(std::move(source));
    TextNode leaf{TextNode::Kind::List, {}, {}};
    std::size_t start = 0;
    while (start <= code.size()) {
        const std::size_t comma = code.find(u',', start);
        leaf.children.push_back(TextNode{
            TextNode::Kind::Value,
            code.substr(start, comma == std::u16string::npos ? std::u16string::npos
                                                            : comma - start),
            {}});
        if (comma == std::u16string::npos) {
            break;
        }
        start = comma + 1;
    }
    path.children.push_back(std::move(leaf));
    layout.children[5] = std::move(path);
}

bool groupPropertyInRange(int value, int maximum, const char16_t* what,
                          std::u16string* error) {
    if (value < -1 || value > maximum) {
        setError(error, std::u16string(what) + u": недопустимое значение " +
                            numberText(static_cast<std::uint64_t>(value < 0 ? 0 : value)));
        return false;
    }
    return true;
}

bool patchFormGroupLayout(TextNode* item, const FormGroupLayout& props,
                          std::u16string* error) {
    if (props.orientation < 0 && props.behavior < 0 && props.representation < 0 &&
        props.showTitle < 0 && props.collapsed < 0 && props.horizontalSpacing < 0 &&
        props.verticalSpacing < 0 && props.horizontalAlign < 0 &&
        props.verticalAlign < 0 && props.throughAlign < 0 && props.showLeftMargin < 0 &&
        props.childItemsWidth < 0 && props.controlRepresentation < 0 &&
        props.childrenAlign < 0 && !props.writeBackColor && !props.writeCollapsedTitle &&
        !props.writeFormat && props.currentRowUse < 0 && !props.writeTitleDataPath) {
        return true;
    }
    if (!groupPropertyInRange(props.orientation, 3, u"Ориентация группы", error) ||
        !groupPropertyInRange(props.behavior, 2, u"Поведение группы", error) ||
        !groupPropertyInRange(props.representation, 3, u"Представление группы", error) ||
        !groupPropertyInRange(props.horizontalSpacing, 5, u"Отступ по горизонтали", error) ||
        !groupPropertyInRange(props.verticalSpacing, 5, u"Отступ по вертикали", error) ||
        !groupPropertyInRange(props.horizontalAlign, 3, u"Выравнивание по горизонтали", error) ||
        !groupPropertyInRange(props.verticalAlign, 3, u"Выравнивание по вертикали", error) ||
        !groupPropertyInRange(props.throughAlign, 2, u"«Через интервал»", error) ||
        !groupPropertyInRange(props.childItemsWidth, 5, u"Ширина колонок группы", error) ||
        !groupPropertyInRange(props.controlRepresentation, 1, u"Представление управления",
                              error)) {
        return false;
    }
    if (props.childrenAlign >= 0 && props.childrenAlign < 1) {
        setError(error, u"Выравнивание детей: недопустимое значение 0");
        return false;
    }
    if (props.childrenAlign == 4 || props.childrenAlign > 6) {
        setError(error, u"Выравнивание детей: значение " +
                            numberText(static_cast<std::uint64_t>(props.childrenAlign)) +
                            u" не измерено (поддержаны 1, 2, 3, 5 и 6)");
        return false;
    }
    if (!groupPropertyInRange(props.currentRowUse, 2, u"Текущая строка", error)) {
        return false;
    }
    TextNode* layout = item == nullptr ? nullptr : findFormLayoutNode(*item, u"29");
    if (layout == nullptr || layout->children.size() < 29) {
        setError(error, u"У группы нет узла расположения");
        return false;
    }
    TextNode color;
    if (props.writeBackColor && !formColorNode(props.backColor, &color, error)) {
        return false;
    }
    static constexpr int kOrientation[4][3] = {
        {0, 0, 0},  // вертикальная
        {1, 1, 1},  // горизонтальная
        {1, 1, 3},  // всегда горизонтальная
        {1, 2, 2},  // горизонтальная, если помещается
    };
    static constexpr int kBehavior[3][3] = {
        {0, 0, 0},  // обычное
        {1, 1, 1},  // сворачиваемое
        {1, 2, 2},  // всплывающее
    };
    if (props.orientation >= 0) {
        setIntegerChild(*layout, 1, kOrientation[props.orientation][0]);
        setIntegerChild(*layout, 22, kOrientation[props.orientation][1]);
        setIntegerChild(*layout, 27, kOrientation[props.orientation][2]);
    }
    if (props.behavior >= 0) {
        setIntegerChild(*layout, 10, kBehavior[props.behavior][0]);
        setIntegerChild(*layout, 24, kBehavior[props.behavior][1]);
        setIntegerChild(*layout, 28, kBehavior[props.behavior][2]);
    }
    if (props.representation >= 0) {
        setIntegerChild(*layout, 3, props.representation);
    }
    if (props.showTitle >= 0) {
        setIntegerChild(*layout, 4, props.showTitle != 0 ? 1 : 0);
    }
    if (props.collapsed >= 0) {
        setIntegerChild(*layout, 12, props.collapsed != 0 ? 1 : 0);
    }
    if (props.childItemsWidth >= 0) {
        setIntegerChild(*layout, 2, props.childItemsWidth);
    }
    if (props.writeBackColor) {
        if (layout->children.size() > 9) {
            layout->children[9] = std::move(color);
        }
    }
    if (props.controlRepresentation >= 0) {
        setIntegerChild(*layout, 11, props.controlRepresentation);
    }
    if (props.showLeftMargin >= 0) {
        setIntegerChild(*layout, 13, props.showLeftMargin != 0 ? 1 : 0);
    }
    if (props.writeCollapsedTitle) {
        setLocalizedText(*layout, 14, props.collapsedTitle);
    }
    if (props.horizontalSpacing >= 0) {
        setIntegerChild(*layout, 15, props.horizontalSpacing);
    }
    if (props.verticalSpacing >= 0) {
        setIntegerChild(*layout, 16, props.verticalSpacing);
    }
    if (props.horizontalAlign >= 0) {
        setIntegerChild(*layout, 17, props.horizontalAlign);
    }
    if (props.verticalAlign >= 0) {
        setIntegerChild(*layout, 18, props.verticalAlign);
    }
    if (props.throughAlign >= 0) {
        setIntegerChild(*layout, 19, props.throughAlign);
    }
    if (props.childrenAlign >= 0) {
        setIntegerChild(*layout, 20, props.childrenAlign);
    }
    if (props.writeTitleDataPath) {
        setTitleDataPathChild(*layout, props.titleDataPathCode);
    }
    if (props.writeFormat) {
        setLocalizedText(*layout, 6, props.format);
    }
    if (props.currentRowUse >= 0) {
        setIntegerChild(*layout, 25, props.currentRowUse);
    }
    return true;
}

std::size_t formItemChildCount(const TextNode& item) {
    const std::size_t nameIndex = formItemNameIndex(item);
    if (nameIndex == kNoFormItemName) {
        return 0;
    }
    const std::size_t countIndex = nameIndex + 15;
    if (countIndex >= item.children.size() || !item.children[countIndex].isInteger()) {
        return 0;
    }
    const std::int64_t count = item.children[countIndex].toInteger();
    if (count < 0 || count > 512) {
        return 0;
    }
    return static_cast<std::size_t>(count);
}

bool patchFormGroupRecord(TextNode* item, const FormGroupRecord& props,
                          std::u16string* error) {
    if (props.enabled < 0 && props.readOnly < 0 && props.width < 0 && props.height < 0 &&
        props.horizontalStretch < 0 && props.verticalStretch < 0 && props.visible < 0 &&
        props.toolTipRepresentation < 0 && props.groupHorizontalAlign < 0 &&
        props.groupVerticalAlign < 0 && !props.writeTitleTextColor &&
        !props.titleFont.write && !props.writeShortcut) {
        return true;
    }
    if (item == nullptr) {
        setError(error, u"Запись группы короче измеренной");
        return false;
    }
    const std::size_t nameIndex = formItemNameIndex(*item);
    if (nameIndex == kNoFormItemName || item->children.size() < nameIndex + 23) {
        setError(error, u"Запись группы короче измеренной");
        return false;
    }
    const int kind = formItemKindBeforeName(*item);
    if (kind != -1 && kind != 3 && kind != 4 && kind != 5 && kind != 6) {
        setError(error, u"Свойства записи поддержаны у страницы, группы "
                        u"страниц, обычной группы и группы кнопок");
        return false;
    }
    const std::size_t childCount = formItemChildCount(*item);
    const std::size_t visibleIndex = nameIndex + 16 + 2 * childCount;
    const std::size_t toolTipIndex = visibleIndex + 1;
    if (item->children.size() <= toolTipIndex ||
        !item->children[visibleIndex].isInteger() ||
        !item->children[toolTipIndex].isInteger()) {
        setError(error, u"Запись контейнера не совпала с замером: по номеру "
                        u"видимости нет целого поля");
        return false;
    }
    const std::size_t groupHorizontalIndex = item->children.size() - 3;
    const std::size_t groupVerticalIndex = item->children.size() - 2;
    if (!groupPropertyInRange(props.toolTipRepresentation, 8, u"Представление подсказки",
                              error) ||
        !groupPropertyInRange(props.groupHorizontalAlign, 3, u"Положение по горизонтали",
                              error) ||
        !groupPropertyInRange(props.groupVerticalAlign, 3, u"Положение по вертикали", error)) {
        return false;
    }
    if (props.toolTipRepresentation == 4) {
        setError(error, u"Представление подсказки: значение 4 не измерено "
                        u"(поддержаны 0, 1, 2, 3, 5, 6, 7 и 8)");
        return false;
    }
    if (props.horizontalStretch > 2 || props.verticalStretch > 2) {
        setError(error, u"Растяжение группы: ожидается 0, 1 или 2");
        return false;
    }
    TextNode color;
    if (props.writeTitleTextColor && !formColorNode(props.titleTextColor, &color, error)) {
        return false;
    }
    if (props.enabled >= 0) {
        setIntegerChild(*item, nameIndex + 4, props.enabled != 0 ? 1 : 0);
    }
    if (props.readOnly >= 0) {
        setIntegerChild(*item, nameIndex + 5, props.readOnly != 0 ? 1 : 0);
    }
    if (props.width >= 0) {
        setIntegerChild(*item, nameIndex + 6, props.width);
    }
    if (props.height >= 0) {
        setIntegerChild(*item, nameIndex + 7, props.height);
    }
    if (props.horizontalStretch >= 0) {
        setIntegerChild(*item, nameIndex + 8, props.horizontalStretch);
    }
    if (props.verticalStretch >= 0) {
        setIntegerChild(*item, nameIndex + 9, props.verticalStretch);
    }
    if (props.writeTitleTextColor) {
        item->children[nameIndex + 10] = std::move(color);
    }
    if (props.visible >= 0) {
        setIntegerChild(*item, visibleIndex, props.visible != 0 ? 1 : 0);
    }
    if (props.toolTipRepresentation >= 0) {
        setIntegerChild(*item, toolTipIndex, props.toolTipRepresentation);
    }
    if (props.groupHorizontalAlign >= 0) {
        setIntegerChild(*item, groupHorizontalIndex, props.groupHorizontalAlign);
    }
    if (props.groupVerticalAlign >= 0) {
        setIntegerChild(*item, groupVerticalIndex, props.groupVerticalAlign);
    }
    if (props.titleFont.write) {
        TextNode font;
        if (!formFontNode(props.titleFont, &font, error)) {
            return false;
        }
        item->children[nameIndex + 11] = std::move(font);
    }
    if (props.writeShortcut) {
        TextNode shortcut;
        if (!formShortcutNode(props.shortcut, &shortcut, error)) {
            return false;
        }
        item->children[nameIndex + 12] = std::move(shortcut);
    }
    return true;
}

/// Layout block of a page — `{18,...}` (ADR-0189).
struct FormPageLayout {
    int showTitle = -1;
    int orientation = -1;
    bool writeBackColor = false;
    std::u16string backColor;
};

bool patchFormPageLayout(TextNode* item, const FormPageLayout& props, std::u16string* error) {
    if (props.showTitle < 0 && props.orientation < 0 && !props.writeBackColor) {
        return true;
    }
    TextNode* block = item == nullptr ? nullptr : findFormLayoutNode(*item, u"18");
    if (block == nullptr || block->children.size() < 20) {
        setError(error, u"У страницы нет блока расположения {18,…}");
        return false;
    }
    if (!groupPropertyInRange(props.orientation, 3, u"Ориентация страницы", error)) {
        return false;
    }
    if (props.showTitle >= 0) {
        setIntegerChild(*block, 6, props.showTitle != 0 ? 1 : 0);
    }
    if (props.orientation >= 0) {
        static constexpr int kOrientation[4][3] = {
            {0, 0, 0},  // вертикальная (и отсутствие <Group>)
            {1, 1, 1},  // горизонтальная
            {1, 1, 3},  // всегда горизонтальная
            {1, 2, 2},  // горизонтальная, если помещается
        };
        setIntegerChild(*block, 2, kOrientation[props.orientation][0]);
        setIntegerChild(*block, 16, kOrientation[props.orientation][1]);
        setIntegerChild(*block, 17, kOrientation[props.orientation][2]);
    }
    if (props.writeBackColor) {
        TextNode color;
        if (!formColorNode(props.backColor, &color, error)) {
            return false;
        }
        block->children[9] = std::move(color);
    }
    return true;
}

/// Layout block of a pages group — `{4, representation, {0,1,0}, 2, 0, flag}`
/// (ADR-0189).
struct FormPagesLayout {
    int representation = -1;
};

bool patchFormPagesLayout(TextNode* item, const FormPagesLayout& props,
                          std::u16string* error) {
    if (props.representation < 0) {
        return true;
    }
    TextNode* block = item == nullptr ? nullptr : findFormLayoutNode(*item, u"4");
    if (block == nullptr || block->children.size() < 6) {
        setError(error, u"У группы страниц нет блока расположения {4,…}");
        return false;
    }
    if (!groupPropertyInRange(props.representation, 2, u"Представление закладок", error)) {
        return false;
    }
    setIntegerChild(*block, 1, props.representation);
    setIntegerChild(*block, 5, props.representation);
    return true;
}

/// Layout block of a button group — `{2, {0}, 2, representation}`; the first
/// field is the command-source reference (ADR-0189, ADR-0190).
struct FormButtonGroupLayout {
    int representation = -1;
    bool writeCommandSource = false;
    TextNode commandSource;
};

constexpr std::u16string_view kFormItemsCollectionGuid =
    u"02023637-7868-4a5f-8576-835a76e0c9ba";
constexpr std::u16string_view kGlobalCommandsCollectionGuid =
    u"2ef6d6fa-847a-485e-8684-d37a3ab5efb8";

bool formCommandSourceNode(TextNode& root, const std::u16string& value, TextNode* out,
                           std::u16string* error) {
    if (out == nullptr) {
        setError(error, u"Источник команд: некуда писать");
        return false;
    }
    TextNode node{TextNode::Kind::List, {}, {}};
    const std::u16string trimmed = v8::base::trim(value);
    if (trimmed.empty()) {
        node.children.push_back(integerNode(0));
        *out = std::move(node);
        return true;
    }
    std::int64_t itemId = 0;
    std::u16string collection(kFormItemsCollectionGuid);
    if (v8::base::equalsIgnoreCase(trimmed, u"Form")) {
        // Команды формы: номер 0 и коллекция её элементов.
    } else if (v8::base::equalsIgnoreCase(trimmed, u"FormCommandPanelGlobalCommands")) {
        collection.assign(kGlobalCommandsCollectionGuid);
    } else if (trimmed.size() > 5 &&
               v8::base::equalsIgnoreCase(trimmed.substr(0, 5), u"Item.")) {
        const std::u16string name = trimmed.substr(5);
        TextNode* target = findFormItemNode(root, name);
        if (target == nullptr || target->children.size() < 2 ||
            !target->children[1].isList() || target->children[1].children.empty() ||
            !target->children[1].children[0].isInteger()) {
            setError(error, u"Источник команд: элемент формы «" + name + u"» не найден");
            return false;
        }
        itemId = target->children[1].children[0].toInteger();
    } else {
        setError(error, u"Источник команд «" + trimmed +
                            u"» не поддержан (пишутся Form, "
                            u"FormCommandPanelGlobalCommands и Item.<имя>)");
        return false;
    }
    node.children.push_back(integerNode(static_cast<int>(itemId)));
    node.children.push_back(TextNode{TextNode::Kind::Value, collection, {}});
    *out = std::move(node);
    return true;
}

bool patchFormButtonGroupLayout(TextNode* item, const FormButtonGroupLayout& props,
                                std::u16string* error) {
    if (props.representation < 0 && !props.writeCommandSource) {
        return true;
    }
    TextNode* block = item == nullptr ? nullptr : findFormLayoutNode(*item, u"2");
    if (block == nullptr || block->children.size() < 4) {
        setError(error, u"У группы кнопок нет блока расположения {2,…}");
        return false;
    }
    if (props.representation >= 0) {
        if (props.representation != 0 && props.representation != 2) {
            setError(error, u"Отображение группы кнопок: недопустимое значение " +
                                numberText(static_cast<std::uint64_t>(props.representation)) +
                                u" (поддержаны 0 — авто и 2 — компактно)");
            return false;
        }
        setIntegerChild(*block, 3, props.representation);
    }
    if (props.writeCommandSource) {
        block->children[1] = props.commandSource;
    }
    return true;
}

/// Font of an element (`<Font>`): layout node of a field, twenty-second field
/// of a button, fifteenth field of a label decoration (ADR-0187, ADR-0188).
bool patchItemFont(TextNode* item, const v8::metadata::FormFontSpec& spec,
                   std::u16string* error) {
    if (item == nullptr || item->children.empty() || !item->children[0].isInteger()) {
        setError(error, u"Элемент формы не записан: шрифт писать некуда");
        return false;
    }
    const std::int64_t typeCode = item->children[0].toInteger();
    const std::size_t nameIndex = formItemNameIndex(*item);
    TextNode* slot = nullptr;
    if (typeCode == 37) {
        const int fieldKind = formItemKindBeforeName(*item);
        std::u16string_view layoutCode;
        std::size_t fontIndex = 0;
        switch (fieldKind) {
        case 2:
            layoutCode = u"36";
            fontIndex = 40;
            break;
        case 1:
            layoutCode = u"11";
            fontIndex = 10;
            break;
        case 3:
            layoutCode = u"11";
            fontIndex = 7;
            break;
        case 4:
            layoutCode = u"10";
            fontIndex = 12;
            break;
        case 8:
            layoutCode = u"6";
            fontIndex = 10;
            break;
        default:
            setError(error, u"У поля этого вида место шрифта не измерено: шрифт не пишется");
            return false;
        }
        TextNode* layout = findFormLayoutNode(*item, layoutCode);
        if (layout == nullptr) {
            setError(error, u"У поля нет узла расположения {" + std::u16string(layoutCode) +
                                u",…}: шрифт не пишется");
            return false;
        }
        if (layout->children.size() > fontIndex) {
            slot = &layout->children[fontIndex];
        }
    } else if (typeCode == 31) {
        // The button font is seventeen fields after the name: field 22 of the
        // template record, field 23 of a platform-written record (name 6).
        if (nameIndex != kNoFormItemName && item->children.size() > nameIndex + 17) {
            slot = &item->children[nameIndex + 17];
        }
    } else if (typeCode == 12) {
        // The decoration font is nine fields after the name (field 15 of both
        // the template and platform records).
        if (nameIndex != kNoFormItemName && item->children.size() > nameIndex + 9) {
            slot = &item->children[nameIndex + 9];
        }
    } else {
        setError(error, u"Шрифт пишется только у поля, кнопки и надписи");
        return false;
    }
    if (slot == nullptr) {
        setError(error, u"Запись элемента короче измеренной: шрифт не пишется");
        return false;
    }
    TextNode font;
    if (!formFontNode(spec, &font, error)) {
        return false;
    }
    *slot = std::move(font);
    return true;
}

/// Indices of the two localized records after the element name, for groups,
/// buttons, decorations and tables.
std::vector<std::size_t> localizedSlotsAfterName(const TextNode& item) {
    std::vector<std::size_t> slots;
    if (item.children.size() <= 6) {
        return slots;
    }
    for (std::size_t i = 7; i < item.children.size() && slots.size() < 2; ++i) {
        if (isItemList(item.children[i])) {
            break;
        }
        if (isLocalizedRecordNode(item.children[i])) {
            slots.push_back(i);
        }
    }
    return slots;
}

/// Element kind in the table of measured event GUIDs (`InputField`,
/// `LabelDecoration`, `Pages`, `Table`) — the same tag as in `Form.xml`.
/// Empty when the kind has no measured events (buttons, usual groups, pages).
std::u16string formItemEventTag(const TextNode& item) {
    if (item.children.empty() || !item.children[0].isInteger()) {
        return {};
    }
    const std::int64_t code = item.children[0].toInteger();
    if (code == 37) {
        if (item.children.size() <= 5 || formItemKindBeforeName(item) < 0) {
            return {};
        }
        switch (formItemKindBeforeName(item)) {
        case 1:
            return u"LabelField";
        case 2:
            return u"InputField";
        case 3:
            return u"CheckBoxField";
        case 4:
            return u"PictureField";
        case 5:
            return u"RadioButtonField";
        case 6:
            return u"SpreadSheetDocumentField";
        case 7:
            return u"TextDocumentField";
        case 8:
            return u"CalendarField";
        case 9:
            return u"ProgressBarField";
        case 10:
            return u"TrackBarField";
        case 11:
            return u"ChartField";
        case 14:
            return u"GraphicalSchemaField";
        case 15:
            return u"HTMLDocumentField";
        case 17:
            return u"FormattedDocumentField";
        case 19:
            return u"PlannerField";
        case 20:
            return u"PDFDocumentField";
        default:
            return {};
        }
    }
    if (code == 12) {
        // Picture decoration is kind 1 before the name.
        return formItemKindBeforeName(item) == 1 ? u"PictureDecoration" : u"LabelDecoration";
    }
    if (code == 22) {
        // Only the pages group (kind 3) has measured events (OnCurrentPageChange).
        return formItemKindBeforeName(item) == 3 ? u"Pages" : std::u16string();
    }
    if (code >= 48 && code <= 55) {
        return u"Table";
    }
    return {};
}

void storeFormEventRecord(TextNode& node, const v8::metadata::FormEventSlot& slot,
                          const std::vector<v8::metadata::FormEventBinding>& events,
                          const std::u16string& tag, bool documentForm) {
    TextNode record = v8::metadata::makeFormEventRecord(events, tag, documentForm, nullptr);
    TextNode& container = slot.container == v8::metadata::FormEventSlot::npos
                              ? node
                              : node.children[slot.container];
    container.children[slot.record] = std::move(record);
}

/// Patches the event set of an element or of the form itself (ADR-0192).
bool patchFormEvents(TextNode& node, const v8::metadata::FormEventEdit& edit,
                     const std::u16string& tag, bool documentForm, std::u16string* error) {
    std::vector<v8::metadata::FormEventBinding> current;
    v8::metadata::readFormEvents(node, &current);
    const std::vector<v8::metadata::FormEventBinding> updated =
        v8::metadata::applyFormEventEdit(current, edit);
    for (const v8::metadata::FormEventBinding& binding : updated) {
        if (v8::metadata::formEventGuid(tag, binding.name, documentForm).empty()) {
            setError(error, u"Событие «" + binding.name + u"» у вида " + tag +
                                u" не измерено: правка не записана");
            return false;
        }
    }
    const std::vector<v8::metadata::FormEventSlot> slots =
        v8::metadata::formEventSlots(node);
    const auto recordCount = [&node](const v8::metadata::FormEventSlot& slot) {
        const TextNode& container = slot.container == v8::metadata::FormEventSlot::npos
                                        ? node
                                        : node.children[slot.container];
        if (slot.record >= container.children.size()) {
            return std::int64_t{0};
        }
        const TextNode& record = container.children[slot.record];
        if (record.children.empty() || !record.children[0].isInteger()) {
            return std::int64_t{0};
        }
        return record.children[0].toInteger();
    };
    std::ptrdiff_t direct = -1;
    std::ptrdiff_t nested = -1;
    std::ptrdiff_t directEmpty = -1;
    std::ptrdiff_t nestedEmpty = -1;
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const bool isDirect = slots[i].container == v8::metadata::FormEventSlot::npos;
        const bool filled = recordCount(slots[i]) > 0;
        std::ptrdiff_t& pick = isDirect ? direct : nested;
        std::ptrdiff_t& empty = isDirect ? directEmpty : nestedEmpty;
        if (filled && pick < 0) {
            pick = static_cast<std::ptrdiff_t>(i);
        } else if (!filled && empty < 0) {
            empty = static_cast<std::ptrdiff_t>(i);
        }
    }
    if (direct < 0) {
        direct = directEmpty;
    }
    if (nested < 0) {
        nested = nestedEmpty;
    }
    if (direct < 0 && nested < 0) {
        setError(error, u"У элемента нет записи набора обработчиков: место событий "
                        u"этого вида не измерено");
        return false;
    }
    std::vector<v8::metadata::FormEventBinding> inDirect;
    std::vector<v8::metadata::FormEventBinding> inNested;
    if (direct >= 0 && nested >= 0) {
        for (const v8::metadata::FormEventBinding& binding : updated) {
            if (binding.name == u"OnChange") {
                inDirect.push_back(binding);
            } else {
                inNested.push_back(binding);
            }
        }
    } else if (direct >= 0) {
        inDirect = updated;
    } else {
        inNested = updated;
    }
    if (direct >= 0) {
        storeFormEventRecord(node, slots[static_cast<std::size_t>(direct)], inDirect, tag,
                             documentForm);
    }
    if (nested >= 0) {
        storeFormEventRecord(node, slots[static_cast<std::size_t>(nested)], inNested, tag,
                             documentForm);
    }
    for (std::size_t i = 0; i < slots.size(); ++i) {
        if (static_cast<std::ptrdiff_t>(i) == direct ||
            static_cast<std::ptrdiff_t>(i) == nested) {
            continue;
        }
        storeFormEventRecord(node, slots[i], {}, tag, documentForm);
    }
    return true;
}

/// Name of the first property of a usual group that is not measured for this
/// container kind (ADR-0185, ADR-0189).
std::u16string firstUnsupportedContainerProperty(const v8::metadata::FormItemUpdate& draft,
                                                 int kind) {
    const bool page = kind == 4;
    if (draft.updateOrientation && !page) {
        return u"Ориентация";
    }
    if (draft.updateShowTitle && !page) {
        return u"Показ заголовка";
    }
    if (draft.updateBackColor && !page) {
        return u"Цвет фона";
    }
    if (draft.updateRepresentation) {
        return u"Представление группы";
    }
    if (draft.updateBehavior) {
        return u"Поведение группы";
    }
    if (draft.updateCollapsed) {
        return u"Свёрнутость";
    }
    if (draft.updateHorizontalSpacing) {
        return u"Отступ по горизонтали";
    }
    if (draft.updateVerticalSpacing) {
        return u"Отступ по вертикали";
    }
    if (draft.updateHorizontalAlign) {
        return u"Выравнивание по горизонтали";
    }
    if (draft.updateVerticalAlign) {
        return u"Выравнивание по вертикали";
    }
    if (draft.updateThroughAlign) {
        return u"«Через интервал»";
    }
    if (draft.updateShowLeftMargin) {
        return u"Левое поле";
    }
    if (draft.updateChildItemsWidth) {
        return u"Ширина колонок";
    }
    if (draft.updateChildrenAlign) {
        return u"Выравнивание детей";
    }
    if (draft.updateControlRepresentation) {
        return u"Представление управления";
    }
    if (draft.updateCollapsedTitle) {
        return u"Заголовок свёрнутой группы";
    }
    if (draft.updateFormat) {
        return u"Формат";
    }
    if (draft.updateCurrentRowUse) {
        return u"Текущая строка";
    }
    if (draft.updateTitleDataPath) {
        return u"Путь к данным заголовка";
    }
    return {};
}

/// Third root element of a form — the module text (ADR-0193).
TextNode* formModuleNode(TextNode& root) {
    constexpr std::size_t kModuleIndex = 2;
    while (root.children.size() <= kModuleIndex) {
        TextNode empty;
        empty.kind = TextNode::Kind::String;
        root.children.push_back(std::move(empty));
    }
    return &root.children[kModuleIndex];
}

/// Appends handler stubs for the given events to the form module, as the
/// Configurator does (ADR-0193).  A module that already declares the procedure
/// is left untouched.
bool ensureFormHandlersInRoot(TextNode& root, const std::u16string& tag,
                              const v8::metadata::FormEventEdit& edit,
                              v8::metadata::FormWriteResult* result, std::u16string* error) {
    if (edit.set.empty()) {
        return true;
    }
    TextNode* module = formModuleNode(root);
    std::u16string text = module->isList() ? std::u16string() : module->value;
    std::vector<std::u16string> created;
    if (!v8::metadata::ensureFormHandlers(text, tag, edit.set, &created, error)) {
        return false;
    }
    if (created.empty()) {
        return true;
    }
    module->kind = TextNode::Kind::String;
    module->value = std::move(text);
    module->children.clear();
    if (result != nullptr) {
        for (std::u16string& handler : created) {
            result->handlersCreated.push_back(std::move(handler));
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Containers, item lookup by name and templates (ADR-0177..ADR-0183).
// ---------------------------------------------------------------------------

constexpr std::u16string_view kFormCommandCollection =
    u"409b9a53-7f7e-4178-86c1-33176c7c7a7a";
constexpr std::u16string_view kCommandBarChildCollection =
    u"a9f3b1ac-f51b-431e-b102-55a69acdecad";
constexpr std::u16string_view kGroupsCollection =
    u"cd5394d0-7dda-4b56-8927-93ccbe967a01";
constexpr std::u16string_view kDecorationCollection =
    u"3d3cb80c-508b-41fa-8a18-680cdf5f1712";

/// Button of the command bar, taken from a 8.3.27 form: field 31 is the
/// command reference, the tooltip is a nested decoration node.
constexpr std::u16string_view kFormButtonTemplate =
    u"{31,{12,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,\"BTN\",{1,0},1,{1,409b9a53-7f7e-4178-86c1-3"
    u"3176c7c7a7a},{0},3,0,0,0,2,2,0,0,0,{3,4,{0}},{3,4,{0}},{3,4,{0}},{7,3,0,1,100},{0,0,0},0,{4,0,{0"
    u"},\"\",-1,-1,1,0,\"\"},1,{\"Pattern\"},\"\",2,0,1,{12,{13,02023637-7868-4a5f-8576-835a76e0c9ba},"
    u"0,0,0,0,\"BTN_TOOLTIP\",{1,0},{1,0},1,0,0,2,2,{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{5,0,0,3,0,{0,1,"
    u"0},{3,4,{0}},{3,4,{0}},{3,0,{0},0,1,0,48312c09-257f-4b29-b280-284dd89efc1e}},0,1,2,{1,{1,0},0},0"
    u",0,1,0,0,1,0,3,3,0,0},{\"U\"},1,0,0,1,0,0,0,3,3,3,0,0,0,0,0,0,1,0}";

/// Form command record, taken from a 8.3.27 form: reference `{id, collection}`,
/// name, localized title and the action handler name.
constexpr std::u16string_view kFormCommandTemplate =
    u"{9,{1,409b9a53-7f7e-4178-86c1-33176c7c7a7a},\"CMD\",{1,1,{\"ru\",\"TITLE\"}},{1,0},{0,{0,{\"B\","
    u"1},0}},{0,0,0},{4,0,{0},\"\",-1,-1,1,0,\"\"},\"ACTION\",3,0,0,{0,0},1,0,1,0,0,2}";

/// Label decoration, taken from a 8.3.27 form.
constexpr std::u16string_view kFormDecorationTemplate =
    u"{12,{12,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,0,\"DEC\",{1,1,{\"ru\",\"TITLE\"}},"
    u"{1,0},1,0,0,2,2,{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{5,0,0,3,0,{0,1,0},{3,4,{0}},{3,4,{0}},"
    u"{3,0,{0},0,1,0,48312c09-257f-4b29-b280-284dd89efc1e}},1,{22,{0},0,0,0,8,\"DECCTX\",{1,0},"
    u"{1,0},0,1,0,0,0,2,2,{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{1,1},0,1,0,0,0,3,3,0},1,2,"
    u"{1,{1,1,{\"ru\",\"TITLE\"}},0},0,1,{12,{13,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,0,"
    u"\"DECTIP\",{1,0},{1,0},1,0,0,2,2,{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{5,0,0,3,0,{0,1,0},"
    u"{3,4,{0}},{3,4,{0}},{3,0,{0},0,1,0,48312c09-257f-4b29-b280-284dd89efc1e}},0,1,2,{1,{1,0},0},"
    u"0,0,1,0,0,1,0,3,3,0,0},1,0,0,1,0,3,3,0,0}";

/// Pages group: element code 22, group kind 3, layout block `{4,1,{0,1,0},2,0,1}`.
constexpr std::u16string_view kFormPagesTemplate =
    u"{22,{12,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,3,\"PG\",{1,0},{1,0},0,1,0,0,0,2,2,"
    u"{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{4,1,{0,1,0},2,0,1},0,1,0,1,"
    u"{12,{13,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,0,\"PGTIP\",{1,0},{1,0},1,0,0,2,2,"
    u"{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{5,0,0,3,0,{0,1,0},{3,4,{0}},{3,4,{0}},"
    u"{3,0,{0},0,1,0,48312c09-257f-4b29-b280-284dd89efc1e}},0,1,2,{1,{1,0},0},0,0,1,0,0,1,0,3,3,0,0},"
    u"0,3,3,0}";

/// Page inside a pages group: element code 22, group kind 4, layout block
/// `{18,...}`.
constexpr std::u16string_view kFormPageTemplate =
    u"{22,{14,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,4,\"PG\",{1,0},{1,0},0,1,0,0,0,2,2,"
    u"{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{18,{4,0,{0},\"\",-1,-1,1,0,\"\"},0,0,{0},{1,0},1,"
    u"{\"Pattern\"},\"\",{3,4,{0}},0,0,3,3,0,0,0,0,{3,4,{0}},{7,3,0,1,100}},0,1,0,1,"
    u"{12,{13,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,0,\"PGTIP\",{1,0},{1,0},1,0,0,2,2,"
    u"{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{5,0,0,3,0,{0,1,0},{3,4,{0}},{3,4,{0}},"
    u"{3,0,{0},0,1,0,48312c09-257f-4b29-b280-284dd89efc1e}},0,1,2,{1,{1,0},0},0,0,1,0,0,1,0,3,3,0,0},"
    u"0,3,3,0}";

/// Usual group: element code 22, group kind 5, layout block `{29,...}`.
constexpr std::u16string_view kFormGroupTemplate =
    u"{22,{12,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,5,\"GRP\",{1,0},{1,0},0,1,0,0,0,2,2,"
    u"{3,4,{0}},{7,3,0,1,100},{0,0,0},1,"
    u"{29,1,0,2,1,{0},{1,0},{\"Pattern\"},\"\",{3,4,{0}},1,0,0,1,{1,0},0,0,3,3,2,0,1,2,"
    u"{3,4,{0}},0,2,0,2,3},"
    u"0,1,0,1,"
    u"{12,{13,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,0,\"GRPTIP\",{1,0},{1,0},1,0,0,2,2,"
    u"{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{5,0,0,3,0,{0,1,0},{3,4,{0}},{3,4,{0}},"
    u"{3,0,{0},0,1,0,48312c09-257f-4b29-b280-284dd89efc1e}},0,1,2,{1,{1,0},0},0,0,1,0,0,1,0,3,3,0,0},"
    u"0,3,3,0}";

struct FormItemLocation {
    TextNode* list = nullptr;
    std::size_t itemIndex = 0;
    std::size_t countIndex = 0;
    std::size_t pairStart = 0;
};

/// Index of the standalone command bar in the form header: group kind 9.
std::size_t commandBarItemIndex(const TextNode& header) {
    for (std::size_t i = 0; i < header.children.size(); ++i) {
        const TextNode& child = header.children[i];
        if (!isItemList(child) || child.children[0].scalar() != u"22") {
            continue;
        }
        if (formItemKindBeforeName(child) == 9) {
            return i;
        }
    }
    return header.children.size();
}

/// Counter and pair start of a container record (group, page, command bar):
/// the pair counter sits fifteen fields after the name and the
/// "collection UUID, element" pairs start on the next field.  This is field
/// 21/22 of the template records and 22/23 of platform-written ones, whose
/// name is one field later.
bool containerLayoutOf(const TextNode& item, std::size_t* countIndex, std::size_t* pairStart) {
    const std::size_t nameIndex = formItemNameIndex(item);
    if (nameIndex == kNoFormItemName || item.children.size() <= nameIndex + 16) {
        return false;
    }
    const std::size_t counter = nameIndex + 15;
    if (!item.children[counter].isInteger()) {
        return false;
    }
    *countIndex = counter;
    *pairStart = counter + 1;
    return true;
}

/// Looks for an element by name in a container: counter at countIndex, pairs
/// "collection UUID, element" from pairStart.
bool locateFormItemInList(TextNode& list, std::size_t countIndex, std::size_t pairStart,
                          std::u16string_view name, FormItemLocation* out) {
    if (countIndex >= list.children.size() || !list.children[countIndex].isInteger()) {
        return false;
    }
    const std::int64_t count = list.children[countIndex].toInteger();
    for (std::int64_t i = 0; i < count; ++i) {
        const std::size_t uuidIndex = pairStart + static_cast<std::size_t>(i) * 2;
        const std::size_t itemIndex = uuidIndex + 1;
        if (itemIndex >= list.children.size()) {
            break;
        }
        TextNode& item = list.children[itemIndex];
        if (isItemList(item) && formItemNameText(item) == name) {
            out->list = &list;
            out->itemIndex = itemIndex;
            out->countIndex = countIndex;
            out->pairStart = pairStart;
            return true;
        }
        std::size_t nestedCount = 0;
        std::size_t nestedStart = 0;
        if (item.children.size() > 23 && item.children[21].isInteger() &&
            item.children[22].isGuid()) {
            // Template container: count at 21, pairs at 22.
            nestedCount = 21;
            nestedStart = 22;
        } else if (containerLayoutOf(item, &nestedCount, &nestedStart) &&
                   nestedStart < item.children.size() && item.children[nestedStart].isGuid()) {
            // Platform container: count/name shifted by the property block.
        }
        if (nestedCount != 0 &&
            locateFormItemInList(item, nestedCount, nestedStart, name, out)) {
            return true;
        }
    }
    return false;
}

bool locateFormItem(TextNode& header, std::u16string_view name, FormItemLocation* out) {
    const std::size_t bar = commandBarItemIndex(header);
    if (bar == header.children.size()) {
        return false;
    }
    if (locateFormItemInList(header, bar + 1, bar + 2, name, out)) {
        return true;
    }
    std::size_t nestedCount = 0;
    std::size_t nestedStart = 0;
    if (!containerLayoutOf(header.children[bar], &nestedCount, &nestedStart)) {
        return false;
    }
    return locateFormItemInList(header.children[bar], nestedCount, nestedStart, name, out);
}

struct FormItemContainer {
    TextNode* list = nullptr;
    std::size_t countIndex = 0;
    std::size_t pairStart = 0;
};

/// Group or page view (the integer before the name of element code 22):
/// 3 — pages, 4 — page, 5 — usual group, 6 — button group, 9 — command bar.
int groupViewOf(const TextNode& item) {
    if (!isItemList(item) || item.children[0].scalar() != u"22") {
        return -1;
    }
    return formItemKindBeforeName(item);
}

FormItemContainer containerOfList(TextNode& list, std::size_t countIndex,
                                  std::size_t pairStart) {
    FormItemContainer container;
    container.list = &list;
    container.countIndex = countIndex;
    container.pairStart = pairStart;
    return container;
}

bool topLevelContainer(TextNode& header, FormItemContainer* out) {
    const std::size_t bar = commandBarItemIndex(header);
    if (bar + 1 >= header.children.size() || !header.children[bar + 1].isInteger()) {
        return false;
    }
    *out = containerOfList(header, bar + 1, bar + 2);
    return true;
}

/// Container of a named element: `views` — allowed group kinds, empty means
/// any element with children.
bool namedContainer(TextNode& header, std::u16string_view name, const std::vector<int>& views,
                    FormItemContainer* out) {
    FormItemLocation location;
    if (!locateFormItem(header, name, &location)) {
        return false;
    }
    TextNode& node = location.list->children[location.itemIndex];
    std::size_t countIndex = 0;
    std::size_t pairStart = 0;
    if (!containerLayoutOf(node, &countIndex, &pairStart)) {
        return false;
    }
    if (!views.empty()) {
        const int view = groupViewOf(node);
        bool allowed = false;
        for (const int candidate : views) {
            if (candidate == view) {
                allowed = true;
                break;
            }
        }
        if (!allowed) {
            return false;
        }
    }
    *out = containerOfList(node, countIndex, pairStart);
    return true;
}

bool appendToContainer(FormItemContainer& container, std::u16string_view classUuid,
                       const TextNode& item, std::u16string* error) {
    const std::int64_t count = container.list->children[container.countIndex].toInteger();
    const std::size_t insertAt = container.pairStart + static_cast<std::size_t>(count) * 2;
    if (insertAt > container.list->children.size()) {
        setError(error, u"Повреждён контейнер элементов формы");
        return false;
    }
    container.list->children.insert(
        container.list->children.begin() + static_cast<std::ptrdiff_t>(insertAt),
        TextNode{TextNode::Kind::Value, std::u16string(classUuid), {}});
    container.list->children.insert(
        container.list->children.begin() + static_cast<std::ptrdiff_t>(insertAt + 1), item);
    container.list->children[container.countIndex] = TextNode{
        TextNode::Kind::Value, numberText(static_cast<std::uint64_t>(count + 1)), {}};
    return true;
}

bool detachFormItem(const FormItemLocation& location, TextNode* item,
                    std::u16string* classUuid, std::u16string* error) {
    if (item == nullptr || location.list == nullptr || location.itemIndex == 0 ||
        location.itemIndex >= location.list->children.size() ||
        location.countIndex >= location.list->children.size() ||
        !location.list->children[location.countIndex].isInteger() ||
        !location.list->children[location.itemIndex - 1].isGuid()) {
        setError(error, u"Повреждён контейнер элемента формы");
        return false;
    }
    const std::int64_t count = location.list->children[location.countIndex].toInteger();
    if (count <= 0) {
        setError(error, u"Повреждён счётчик элементов формы");
        return false;
    }
    *classUuid = location.list->children[location.itemIndex - 1].scalar();
    *item = location.list->children[location.itemIndex];
    location.list->children.erase(
        location.list->children.begin() + static_cast<std::ptrdiff_t>(location.itemIndex - 1),
        location.list->children.begin() + static_cast<std::ptrdiff_t>(location.itemIndex + 1));
    location.list->children[location.countIndex] = TextNode{
        TextNode::Kind::Value, numberText(static_cast<std::uint64_t>(count - 1)), {}};
    return true;
}

bool patchGroupLikeNumbers(TextNode* node, const std::u16string& id,
                           const std::u16string& tooltipId, std::size_t tooltipIndex,
                           std::u16string* error) {
    if (node == nullptr || node->children.size() <= tooltipIndex ||
        !node->children[1].isList() || node->children[1].children.empty() ||
        !node->children[tooltipIndex].isList() ||
        node->children[tooltipIndex].children.size() <= 1 ||
        !node->children[tooltipIndex].children[1].isList()) {
        setError(error, u"Шаблон элемента формы не соответствует замеру");
        return false;
    }
    node->children[1].children[0] = TextNode{TextNode::Kind::Value, id, {}};
    node->children[tooltipIndex].children[1].children[0] =
        TextNode{TextNode::Kind::Value, tooltipId, {}};
    return true;
}

bool hasFormButtons(const TextNode& node) {
    if (isItemList(node) && !node.children.empty() && node.children[0].scalar() == u"31") {
        return true;
    }
    for (const TextNode& child : node.children) {
        if (hasFormButtons(child)) {
            return true;
        }
    }
    return false;
}

/// The platform adds four interface records before the element counter and
/// inserts `24, {"B",0}, 25, {"U"}, 26, {"B",1}` when the first button appears
/// (ADR-0177).
bool patchHeaderForFirstButton(TextNode* header) {
    if (header == nullptr || header->children.size() <= 21) {
        return false;
    }
    if (!header->children[18].isInteger() || header->children[18].toInteger() != 1) {
        return false;
    }
    TextNode barFlag{TextNode::Kind::List, {}, {}};
    barFlag.children.push_back(TextNode{TextNode::Kind::String, u"B", {}});
    barFlag.children.push_back(TextNode{TextNode::Kind::Value, u"0", {}});
    TextNode usage{TextNode::Kind::List, {}, {}};
    usage.children.push_back(TextNode{TextNode::Kind::String, u"U", {}});
    TextNode defaultFlag{TextNode::Kind::List, {}, {}};
    defaultFlag.children.push_back(TextNode{TextNode::Kind::String, u"B", {}});
    defaultFlag.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
    std::vector<TextNode> inserted;
    inserted.push_back(TextNode{TextNode::Kind::Value, u"24", {}});
    inserted.push_back(std::move(barFlag));
    inserted.push_back(TextNode{TextNode::Kind::Value, u"25", {}});
    inserted.push_back(std::move(usage));
    inserted.push_back(TextNode{TextNode::Kind::Value, u"26", {}});
    inserted.push_back(std::move(defaultFlag));
    header->children.insert(header->children.begin() + 21, inserted.begin(), inserted.end());
    header->children[18] = TextNode{TextNode::Kind::Value, u"4", {}};
    return true;
}

bool unpatchHeaderAfterLastButton(TextNode* header) {
    if (header == nullptr || header->children.size() <= 26) {
        return false;
    }
    if (!header->children[18].isInteger() || header->children[18].toInteger() != 4) {
        return false;
    }
    for (std::size_t i = 21; i < 27; i += 2) {
        if (!header->children[i].isInteger()) {
            return false;
        }
    }
    if (header->children[22].isList()) {
        if (header->children[22].children.size() != 2 ||
            header->children[22].children[0].scalar() != u"B" ||
            header->children[22].children[1].scalar() != u"0") {
            return false;
        }
    }
    header->children.erase(header->children.begin() + 21, header->children.begin() + 27);
    header->children[18] = TextNode{TextNode::Kind::Value, u"1", {}};
    return true;
}

std::int64_t maximumCommandId(const TextNode& commands) {
    std::int64_t maximum = 0;
    for (std::size_t i = 2; i < commands.children.size(); ++i) {
        const TextNode& entry = commands.children[i];
        if (!entry.isList() || entry.children.size() < 2 || !entry.children[1].isList() ||
            entry.children[1].children.empty()) {
            continue;
        }
        if (entry.children[1].children[0].isInteger()) {
            const std::int64_t id = entry.children[1].children[0].toInteger();
            if (id > maximum) {
                maximum = id;
            }
        }
    }
    return maximum;
}

bool replaceTemplateToken(std::u16string* text, std::u16string_view token,
                          std::u16string_view value) {
    const std::size_t position = text->find(token);
    if (position == std::u16string::npos) {
        return false;
    }
    text->replace(position, token.size(), value);
    return true;
}

/// Explains why "name" cannot receive a field: it is missing, a pages group, a
/// command bar or not a group at all.
void describeWrongContainer(TextNode& header, const std::u16string& name,
                            std::u16string* error) {
    const std::size_t bar = commandBarItemIndex(header);
    if (bar < header.children.size() && formItemNameText(header.children[bar]) == name) {
        setError(error, u"«" + name + u"» — командная панель, а не группа формы");
        return;
    }
    FormItemLocation found;
    if (!locateFormItem(header, name, &found)) {
        setError(error, u"Группа «" + name + u"» не найдена");
        return;
    }
    switch (groupViewOf(found.list->children[found.itemIndex])) {
    case 3:
        setError(error, u"«" + name +
                            u"» — группа страниц: поле кладут на страницу, а не в группу "
                            u"страниц");
        return;
    case 6:
        setError(error, u"«" + name + u"» — группа кнопок: поле в неё не кладётся");
        return;
    default:
        setError(error, u"«" + name +
                            u"» — не группа и не страница: приёмником поля может быть "
                            u"только группа или страница");
        return;
    }
}

// ---------------------------------------------------------------------------
// Loading and saving one form payload of an external object.
// ---------------------------------------------------------------------------

struct ExternalFormEdit {
    Document document;
    std::u16string formUuid;
    Element* payload = nullptr;
    TextNode root;
};

/// Loads the container, resolves the form by name and parses `<uuid>.0` into
/// `edit->root`.  `edit->payload` points at the element inside `edit->document`.
bool loadExternalFormForEdit(const std::filesystem::path& path,
                             std::u16string_view formNameIn, ExternalFormEdit* edit,
                             std::u16string* error) {
    const std::u16string formName = v8::base::trim(formNameIn);
    *edit = ExternalFormEdit{};
    if (formName.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    if (!loadDocument(path, &edit->document, error)) {
        return false;
    }
    const std::optional<std::u16string> uuid =
        formUuidByName(edit->document, formName, error);
    if (!uuid.has_value()) {
        if (error == nullptr || error->empty()) {
            setError(error, u"Форма «" + formName + u"» не найдена");
        }
        return false;
    }
    Element* payload = findElement(edit->document.elements, *uuid + u".0");
    if (payload == nullptr) {
        setError(error, u"У формы «" + formName + u"» нет элемента с описанием");
        return false;
    }
    const std::optional<std::u16string> text = decodeElement(payload->payload, error);
    if (!text.has_value()) {
        return false;
    }
    TextNode root;
    if (!parseDocumentText(*text, &root, error)) {
        return false;
    }
    edit->formUuid = *uuid;
    edit->payload = payload;
    edit->root = std::move(root);
    return true;
}

/// Serializes the patched tree back into `<uuid>.0` and saves the container.
bool saveExternalFormEdit(ExternalFormEdit& edit, v8::metadata::FormWriteResult* result,
                          std::u16string* error) {
    if (edit.payload == nullptr) {
        setError(error, u"Форма не загружена");
        return false;
    }
    edit.payload->payload = textBytes(serializeText1C(edit.root));
    if (!saveDocument(edit.document, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = edit.formUuid;
    }
    return true;
}

/// Code of the object-attribute path in a group's title data path.  External
/// objects have no standard `Код`/`Наименование`: only their own attributes
/// are addressed, by UUID (`0,<uuid>`), like user attributes of a catalog.
bool externalFormTitleDataPathCode(Document& document, std::u16string_view path,
                                   std::u16string* code, std::u16string* error) {
    std::u16string attribute = v8::base::trim(path);
    code->clear();
    if (attribute.empty() || v8::base::equalsIgnoreCase(attribute, u"auto") ||
        v8::base::equalsIgnoreCase(attribute, u"нет")) {
        return true;
    }
    const std::u16string objectPrefix = u"Объект.";
    const std::u16string reportPrefix = u"Отчет.";
    if (attribute.size() > objectPrefix.size() &&
        attribute.compare(0, objectPrefix.size(), objectPrefix) == 0) {
        attribute = attribute.substr(objectPrefix.size());
    } else if (attribute.size() > reportPrefix.size() &&
               attribute.compare(0, reportPrefix.size(), reportPrefix) == 0) {
        attribute = attribute.substr(reportPrefix.size());
    }
    if (attribute.empty()) {
        setError(error, u"Путь к данным заголовка не задан: после «Объект.» нет реквизита");
        return false;
    }
    if (attribute.find(u'.') != std::u16string::npos ||
        attribute.find(u'[') != std::u16string::npos) {
        setError(error, u"Путь «" + std::u16string(path) +
                            u"» не записывается: поддержан только реквизит объекта "
                            u"(«Объект.Наименование»), но не поля и колонки");
        return false;
    }
    ExternalObjectInfo info;
    fillObjectInfo(document, document.wrapper, &info);
    for (const ExternalAttributeInfo& candidate : info.attributes) {
        if (sameText(candidate.name, attribute)) {
            *code = u"0," + candidate.uuid;
            return true;
        }
    }
    setError(error, u"Реквизит «" + attribute + u"» не найден у объекта");
    return false;
}

// ---------------------------------------------------------------------------
// Form commands (root.child(5)).
// ---------------------------------------------------------------------------

/// Finds a command record by name; records start at field 2 of the section,
/// the two leading fields being `{0, count}`.
TextNode* findFormCommand(TextNode& root, std::u16string_view name) {
    TextNode* commands = root.child(5);
    if (commands == nullptr || !commands->isList()) {
        return nullptr;
    }
    for (std::size_t i = 2; i < commands->children.size(); ++i) {
        TextNode& entry = commands->children[i];
        if (entry.isList() && entry.children.size() > 2 && entry.children[2].isString() &&
            sameText(entry.children[2].scalar(), name)) {
            return &entry;
        }
    }
    return nullptr;
}

/// Appends one command record built from the 8.3.27 template and returns its
/// numeric id to the caller.  Buttons reference the command by this id and
/// the collection GUID stored in the template.
bool appendExternalFormCommand(ExternalFormEdit& edit, std::u16string_view name,
                               std::u16string_view title, std::u16string_view action,
                               std::int64_t* commandId, std::u16string* error) {
    TextNode* commands = edit.root.child(5);
    if (commands == nullptr || !commands->isList() || commands->children.size() < 2) {
        setError(error, u"В форме нет раздела команд");
        return false;
    }
    if (findFormCommand(edit.root, name) != nullptr) {
        setError(error, u"Команда «" + std::u16string(name) + u"» уже есть в форме");
        return false;
    }
    const std::int64_t id = maximumCommandId(*commands) + 1;
    std::u16string commandText(kFormCommandTemplate);
    if (!replaceTemplateToken(&commandText, u"CMD", name) ||
        !replaceTemplateToken(&commandText, u"TITLE", title) ||
        !replaceTemplateToken(&commandText, u"ACTION", action)) {
        setError(error, u"Не разобран шаблон команды формы");
        return false;
    }
    TextNode commandNode;
    if (!parseDocumentText(commandText, &commandNode, error)) {
        return false;
    }
    commandNode.children[1].children[0] =
        TextNode{TextNode::Kind::Value, numberText(static_cast<std::uint64_t>(id)), {}};
    const std::int64_t commandCount = commands->children[1].toInteger();
    commands->children.insert(
        commands->children.begin() + static_cast<std::ptrdiff_t>(2 + commandCount),
        commandNode);
    commands->children[1] = TextNode{
        TextNode::Kind::Value, numberText(static_cast<std::uint64_t>(commandCount + 1)), {}};
    if (commandId != nullptr) {
        *commandId = id;
    }
    return true;
}

/// Button command reference: name index + 3 (`{commandId, collectionGuid}`).
/// The name sits at field 5 in the template-button record and at field 6 in
/// platform-written records, so the index is found by the first identifier
/// string after the reference, the same way `v8::form::parseForm` does it.
const TextNode* buttonCommandReference(const TextNode& button) {
    if (!isItemList(button) || button.children.empty() ||
        button.children[0].toInteger() != 31 || button.children.size() <= 6) {
        return nullptr;
    }
    std::size_t nameIndex = 0;
    for (std::size_t i = 2; i < button.children.size() && i < 8; ++i) {
        const TextNode& candidate = button.children[i];
        if (candidate.isString() && !candidate.scalar().empty() && !candidate.isGuid()) {
            nameIndex = i;
            break;
        }
    }
    if (nameIndex == 0 || nameIndex + 3 >= button.children.size()) {
        return nullptr;
    }
    return &button.children[nameIndex + 3];
}

/// Looks for a button (element code 31) whose command reference points at
/// `{commandId, collectionGuid}` anywhere in the header tree.
bool findButtonReferencingCommand(const TextNode& node, std::int64_t commandId,
                                  std::u16string_view collectionGuid,
                                  std::u16string* buttonName) {
    if (isItemList(node) && !node.children.empty() && node.children[0].isInteger() &&
        node.children[0].toInteger() == 31) {
        const TextNode* reference = buttonCommandReference(node);
        if (reference != nullptr && reference->isList() && reference->children.size() >= 2 &&
            reference->children[0].isInteger() &&
            reference->children[0].toInteger() == commandId &&
            reference->children[1].isGuid() &&
            sameText(reference->children[1].normalizedGuid(), collectionGuid)) {
            if (buttonName != nullptr) {
                *buttonName = formItemNameText(node);
            }
            return true;
        }
    }
    for (const TextNode& child : node.children) {
        if (!child.isList()) {
            continue;
        }
        if (findButtonReferencingCommand(child, commandId, collectionGuid, buttonName)) {
            return true;
        }
    }
    return false;
}

} // namespace

// ---------------------------------------------------------------------------
// Public API: form module, events, header and commands.
// ---------------------------------------------------------------------------

bool readExternalFormModule(const std::filesystem::path& path, std::u16string_view form,
                            v8::metadata::FormModuleInfo* result, std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormModuleInfo{};
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, form, &edit, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = edit.formUuid;
        const TextNode* module = edit.root.child(2);
        if (module != nullptr && !module->isList()) {
            result->text = module->value;
            result->present = !result->text.empty();
        }
    }
    return true;
}

bool writeExternalFormModule(const std::filesystem::path& path, std::u16string_view form,
                             std::u16string_view text, std::u16string* error) {
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, form, &edit, error)) {
        return false;
    }
    TextNode* module = formModuleNode(edit.root);
    module->kind = TextNode::Kind::String;
    // In the form payload the module uses CRLF, exactly as the platform dump
    // writes it (ADR-0193).
    module->value = v8::metadata::normalizeFormModule(text);
    module->children.clear();
    return saveExternalFormEdit(edit, nullptr, error);
}

bool updateExternalFormEvents(const std::filesystem::path& path,
                              const v8::metadata::FormEventsUpdate& draft,
                              v8::metadata::FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(draft.form);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    if (draft.events.empty()) {
        setError(error, u"Не указаны изменения событий формы: нужен --event, "
                        u"--remove-event или --clear-events");
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* header = edit.root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме «" + formWanted + u"» нет заголовка");
        return false;
    }
    // Form events live in the event-set record among the header fields; an
    // external object is never a document form, so `BeforeWrite` uses the
    // non-document GUIDs (ADR-0191).
    if (!patchFormEvents(*header, draft.events, u"Form", false, error)) {
        return false;
    }
    if (draft.createHandlers &&
        !ensureFormHandlersInRoot(edit.root, u"Form", draft.events, result, error)) {
        return false;
    }
    return saveExternalFormEdit(edit, result, error);
}

bool updateExternalFormHeader(const std::filesystem::path& path,
                              const v8::metadata::FormHeaderUpdate& draft,
                              v8::metadata::FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(draft.form);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    if (!draft.updateTitle && !draft.updateAutoTitle &&
        !draft.updateCommandBarLocation && !draft.updateVerticalScroll) {
        setError(error, u"Не указаны свойства заголовка формы: нужны --title, "
                        u"--auto-title, --command-bar или --vertical-scroll");
        return false;
    }
    if (draft.updateCommandBarLocation &&
        (draft.commandBarLocation < 0 || draft.commandBarLocation > 3)) {
        setError(error, u"Положение командной панели: ожидалось 0…3 "
                        u"(нет, авто, сверху, снизу)");
        return false;
    }
    if (draft.updateVerticalScroll && (draft.verticalScroll < 0 || draft.verticalScroll > 3)) {
        setError(error, u"Вертикальная прокрутка: ожидалось 0…3 (авто, "
                        u"использовать, при необходимости, без растягивания)");
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* header = edit.root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме «" + formWanted + u"» нет заголовка");
        return false;
    }
    // Vertical scroll is not in a fixed field: the header ends with a block of
    // 24 fields, the scroll code stands in it twice — 19 and 9 fields from the
    // end (ADR-0198).  Both are written as the platform does; a shorter header
    // is rejected rather than padded with guessed fields.
    const std::size_t headerFields = header->children.size();
    const TextNode* formatMarker = edit.root.child(0);
    const bool measuredFormat = formatMarker != nullptr && formatMarker->isInteger() &&
                                formatMarker->toInteger() == 4;
    const bool scrollFieldsPresent =
        measuredFormat && headerFields > 23 &&
        header->children[headerFields - 19].isInteger() &&
        header->children[headerFields - 9].isInteger();
    if (draft.updateVerticalScroll && !scrollFieldsPresent && draft.verticalScroll != 0) {
        setError(error, u"В заголовке формы «" + formWanted + u"» нет полей прокрутки: полей " +
                            numberText(static_cast<std::uint64_t>(headerFields)) +
                            u", нужно хотя бы 24");
        return false;
    }
    std::size_t required = 0;
    if (draft.updateTitle) {
        required = std::max<std::size_t>(required, 11);
    }
    if (draft.updateAutoTitle) {
        required = std::max<std::size_t>(required, 10);
    }
    if (draft.updateCommandBarLocation) {
        required = std::max<std::size_t>(required, 18);
    }
    if (header->children.size() < required) {
        setError(error, u"Заголовок формы «" + formWanted + u"» короче измеренной записи: "
                        u"полей " +
                            numberText(static_cast<std::uint64_t>(header->children.size())) +
                            u", нужно " + numberText(static_cast<std::uint64_t>(required)));
        return false;
    }
    // Title — field 10, localized string; cleared title is `{1,0}` (ADR-0197).
    if (draft.updateTitle) {
        setLocalizedText(*header, 10, draft.title);
    }
    // Auto title — field 9, 0/1.
    if (draft.updateAutoTitle) {
        setIntegerChild(*header, 9, draft.autoTitle ? 1 : 0);
    }
    // Command bar location — field 17, 0..3 (ADR-0191).
    if (draft.updateCommandBarLocation) {
        setIntegerChild(*header, 17, draft.commandBarLocation);
    }
    // Vertical scroll — two fields of the trailing 24-field block (ADR-0198).
    if (draft.updateVerticalScroll && scrollFieldsPresent) {
        setIntegerChild(*header, headerFields - 19, draft.verticalScroll);
        setIntegerChild(*header, headerFields - 9, draft.verticalScroll);
    }
    return saveExternalFormEdit(edit, result, error);
}

bool addExternalFormCommand(const std::filesystem::path& path,
                            const ExternalFormCommandDraft& draft,
                            std::u16string* error) {
    const std::u16string formWanted = v8::base::trim(draft.form);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    const std::u16string name = v8::base::trim(draft.name);
    if (name.empty()) {
        setError(error, u"Не задано имя команды");
        return false;
    }
    if (!v8::metadata::isValidCatalogName(name, error)) {
        setError(error, u"Недопустимое имя команды: «" + name + u"»");
        return false;
    }
    const std::u16string synonymWanted = v8::base::trim(draft.synonym);
    const std::u16string synonym = synonymWanted.empty() ? name : synonymWanted;
    const std::u16string actionWanted = v8::base::trim(draft.action);
    const std::u16string action = actionWanted.empty() ? name : actionWanted;
    if (!isValidIdentifier(action)) {
        setError(error, u"Недопустимое имя обработчика команды: «" + action + u"»");
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    std::int64_t commandId = 0;
    if (!appendExternalFormCommand(edit, name, synonym, action, &commandId, error)) {
        return false;
    }
    if (draft.createHandlers) {
        v8::metadata::FormEventEdit actionEdit;
        actionEdit.set.push_back(v8::metadata::FormEventBinding{u"Action", action});
        if (!ensureFormHandlersInRoot(edit.root, u"Command", actionEdit, nullptr, error)) {
            return false;
        }
    }
    return saveExternalFormEdit(edit, nullptr, error);
}

bool updateExternalFormCommand(const std::filesystem::path& path,
                               const ExternalFormCommandUpdate& update,
                               std::u16string* error) {
    const std::u16string formWanted = v8::base::trim(update.form);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    const std::u16string name = v8::base::trim(update.name);
    if (name.empty()) {
        setError(error, u"Не задано имя команды");
        return false;
    }
    if (!update.newName.has_value() && !update.synonym.has_value() &&
        !update.action.has_value()) {
        setError(error, u"Не указано, что менять у команды");
        return false;
    }
    const std::u16string newName =
        update.newName.has_value() ? v8::base::trim(*update.newName) : name;
    // Only a requested rename is validated: a platform-written command whose
    // name is unusual can still have its synonym or action edited.
    if (update.newName.has_value() &&
        (newName.empty() || !v8::metadata::isValidCatalogName(newName, error))) {
        setError(error, u"Недопустимое имя команды: «" + newName + u"»");
        return false;
    }
    // An empty action clears the handler name (the CLI prints "(снят)"): the
    // string field becomes empty and no stub is generated.  A non-empty action
    // must be a valid procedure name.
    std::u16string newAction;
    if (update.action.has_value()) {
        newAction = v8::base::trim(*update.action);
        if (!newAction.empty() && !isValidIdentifier(newAction)) {
            setError(error, u"Недопустимое имя обработчика команды: «" + newAction + u"»");
            return false;
        }
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* entry = findFormCommand(edit.root, name);
    if (entry == nullptr) {
        setError(error, u"Команда «" + name + u"» не найдена в форме «" + formWanted + u"»");
        return false;
    }
    if (entry->children.size() < 9 || !entry->children[2].isString()) {
        setError(error, u"Запись команды «" + name + u"» повреждена");
        return false;
    }
    if (!sameText(newName, name)) {
        if (findFormCommand(edit.root, newName) != nullptr) {
            setError(error, u"Команда «" + newName + u"» уже есть в форме");
            return false;
        }
    }
    const std::u16string oldAction = entry->children[8].scalar();
    // The command is addressed by its numeric id and collection GUID, which
    // stay untouched: buttons keep working after a rename (ADR-0217).
    if (update.newName.has_value()) {
        entry->children[2] = stringNode(newName);
    }
    if (update.synonym.has_value()) {
        setLocalizedText(*entry, 3, *update.synonym);
    }
    bool actionChanged = false;
    if (update.action.has_value() && newAction != oldAction) {
        entry->children[8] = stringNode(newAction);
        actionChanged = true;
    }
    if (actionChanged && !newAction.empty() && update.createHandlers) {
        v8::metadata::FormEventEdit actionEdit;
        actionEdit.set.push_back(v8::metadata::FormEventBinding{u"Action", newAction});
        if (!ensureFormHandlersInRoot(edit.root, u"Command", actionEdit, nullptr, error)) {
            return false;
        }
    }
    return saveExternalFormEdit(edit, nullptr, error);
}

bool removeExternalFormCommand(const std::filesystem::path& path, std::u16string_view form,
                               std::u16string_view nameIn, std::u16string* error) {
    const std::u16string formWanted = v8::base::trim(form);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    const std::u16string name = v8::base::trim(nameIn);
    if (name.empty()) {
        setError(error, u"Не задано имя команды");
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* commands = edit.root.child(5);
    if (commands == nullptr || !commands->isList() || commands->children.size() < 2) {
        setError(error, u"В форме «" + formWanted + u"» нет раздела команд");
        return false;
    }
    std::size_t commandIndex = commands->children.size();
    for (std::size_t i = 2; i < commands->children.size(); ++i) {
        TextNode& entry = commands->children[i];
        if (entry.isList() && entry.children.size() > 2 && entry.children[2].isString() &&
            sameText(entry.children[2].scalar(), name)) {
            commandIndex = i;
            break;
        }
    }
    if (commandIndex == commands->children.size()) {
        setError(error, u"Команда «" + name + u"» не найдена в форме «" + formWanted + u"»");
        return false;
    }
    TextNode& entry = commands->children[commandIndex];
    if (entry.children.size() < 2 || !entry.children[1].isList() ||
        entry.children[1].children.size() < 2 ||
        !entry.children[1].children[0].isInteger() ||
        !entry.children[1].children[1].isGuid()) {
        setError(error, u"Запись команды «" + name + u"» повреждена");
        return false;
    }
    const std::int64_t commandId = entry.children[1].children[0].toInteger();
    const std::u16string collectionGuid = entry.children[1].children[1].normalizedGuid();
    TextNode* header = edit.root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме «" + formWanted + u"» нет заголовка");
        return false;
    }
    std::u16string buttonName;
    if (findButtonReferencingCommand(*header, commandId, collectionGuid, &buttonName)) {
        setError(error, u"Команда «" + name + u"» используется кнопкой «" + buttonName +
                            u"»: сначала удалите кнопку");
        return false;
    }
    commands->children.erase(commands->children.begin() +
                             static_cast<std::ptrdiff_t>(commandIndex));
    commands->children[1] = tokenNode(commands->children.size() - 2);
    return saveExternalFormEdit(edit, nullptr, error);
}

// ---------------------------------------------------------------------------
// Public API: element and group properties.
// ---------------------------------------------------------------------------

bool updateExternalFormItem(const std::filesystem::path& path,
                            const v8::metadata::FormItemUpdate& draft,
                            v8::metadata::FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string itemWanted = v8::base::trim(draft.name);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    if (itemWanted.empty()) {
        setError(error, u"Не задано имя элемента формы");
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* item = findFormItemNode(edit.root, itemWanted);
    if (item == nullptr) {
        setError(error, u"Элемент формы «" + itemWanted + u"» не найден");
        return false;
    }
    if (item->children.size() < 7) {
        setError(error, u"Элемент формы «" + itemWanted + u"» повреждён");
        return false;
    }
    const std::u16string typeCode = item->children[0].scalar();
    const bool field = typeCode == u"37";
    const bool group = typeCode == u"19" || typeCode == u"21" || typeCode == u"22";
    const std::size_t nameIndex = formItemNameIndex(*item);
    if (nameIndex == kNoFormItemName && (field || group)) {
        setError(error, u"Элемент формы «" + itemWanted + u"» повреждён");
        return false;
    }
    // Container kind: 3 — pages group, 4 — page, 5 — usual group, 6 — button
    // group.  The record properties are shared by all four (ADR-0189), while
    // the field-20 block differs by kind.
    const int containerKind = group ? formItemKindBeforeName(*item) : -1;

    if (draft.updateTitle || draft.updateTooltip) {
        if (field) {
            // Field offsets are relative to the name: title is name+3, tooltip
            // name+4.  Template fields have their name at field 6, so this is
            // the familiar 9 and 10; platform records with the extra property
            // block have the name at field 7 and the title at 10/11.
            if (draft.updateTitle) {
                setLocalizedText(*item, nameIndex + 3, draft.title);
            }
            if (draft.updateTooltip) {
                setLocalizedText(*item, nameIndex + 4, draft.tooltip);
            }
        } else {
            const std::vector<std::size_t> slots = localizedSlotsAfterName(*item);
            if (draft.updateTitle && !slots.empty()) {
                setLocalizedText(*item, slots[0], draft.title);
            }
            if (draft.updateTooltip && slots.size() > 1) {
                setLocalizedText(*item, slots[1], draft.tooltip);
            }
        }
    }
    if (draft.updateTitleLocation && field) {
        setIntegerChild(*item, nameIndex + 1, draft.titleLocation);
    }
    if (draft.updateVisible && field) {
        setIntegerChild(*item, nameIndex + 37, draft.visible ? 1 : 0);
    }
    if (draft.updateEnabled && field) {
        setIntegerChild(*item, nameIndex + 7, draft.enabled ? 1 : 0);
    }
    if (draft.updateReadOnly && field) {
        setIntegerChild(*item, nameIndex + 8, draft.readOnly ? 1 : 0);
    }

    TextNode* layout = findFormLayoutNode(*item, field ? u"36" : u"29");
    if ((draft.updateWidth || draft.updateHeight || draft.updateMultiLine) && field) {
        if (layout == nullptr) {
            setError(error, u"У поля «" + itemWanted + u"» нет узла макета");
            return false;
        }
        if (draft.updateWidth) {
            setIntegerChild(*layout, 2, draft.width > 0 ? draft.width : 0);
        }
        if (draft.updateHeight) {
            setIntegerChild(*layout, 3, draft.height > 0 ? draft.height : 0);
        }
        if (draft.updateMultiLine) {
            setIntegerChild(*layout, 8, draft.multiLine ? 1 : 2);
        }
    }
    if (group) {
        // Group width, height, availability, visibility and read-only live in
        // the element record itself, not in the layout node (ADR-0185).
        FormGroupRecord record;
        if (draft.updateEnabled) {
            record.enabled = draft.enabled ? 1 : 0;
        }
        if (draft.updateVisible) {
            record.visible = draft.visible ? 1 : 0;
        }
        if (draft.updateReadOnly) {
            record.readOnly = draft.readOnly ? 1 : 0;
        }
        if (draft.updateWidth) {
            record.width = draft.width > 0 ? draft.width : 0;
        }
        if (draft.updateHeight) {
            record.height = draft.height > 0 ? draft.height : 0;
        }
        if (draft.updateStretch) {
            record.horizontalStretch = draft.horizontalStretch;
            record.verticalStretch = draft.verticalStretch;
        }
        if (draft.updateToolTipRepresentation) {
            record.toolTipRepresentation = draft.toolTipRepresentation;
        }
        if (draft.updateGroupHorizontalAlign) {
            record.groupHorizontalAlign = draft.groupHorizontalAlign;
        }
        if (draft.updateGroupVerticalAlign) {
            record.groupVerticalAlign = draft.groupVerticalAlign;
        }
        if (draft.updateTitleTextColor) {
            record.writeTitleTextColor = true;
            record.titleTextColor = draft.titleTextColor;
        }
        if (draft.titleFont.write) {
            record.titleFont = draft.titleFont;
        }
        if (draft.updateShortcut) {
            record.writeShortcut = true;
            record.shortcut = draft.shortcut;
        }
        if (!patchFormGroupRecord(item, record, error)) {
            return false;
        }
    }
    if (draft.font.write) {
        if (!patchItemFont(item, draft.font, error)) {
            return false;
        }
    }
    const bool usualGroupLayoutRequested =
        draft.updateOrientation || draft.updateRepresentation || draft.updateShowTitle ||
        draft.updateBehavior || draft.updateCollapsed || draft.updateHorizontalSpacing ||
        draft.updateVerticalSpacing || draft.updateHorizontalAlign ||
        draft.updateVerticalAlign || draft.updateThroughAlign || draft.updateShowLeftMargin ||
        draft.updateChildItemsWidth || draft.updateChildrenAlign ||
        draft.updateControlRepresentation || draft.updateBackColor ||
        draft.updateCollapsedTitle || draft.updateFormat || draft.updateCurrentRowUse ||
        draft.updateTitleDataPath;
    if (usualGroupLayoutRequested || draft.updatePagesRepresentation ||
        draft.updateButtonGroupRepresentation || draft.updateCommandSource) {
        if (!group) {
            setError(error, u"«" + itemWanted + u"» — не группа: свойство группы не пишется");
            return false;
        }
        if (containerKind == 4) {
            // A page: show title, orientation and background are measured for
            // the {18,...} block (ADR-0189); the rest belongs to a usual group.
            const std::u16string unsupported =
                firstUnsupportedContainerProperty(draft, containerKind);
            if (!unsupported.empty()) {
                setError(error, u"У страницы свойство «" + unsupported +
                                    u"» не измерено (поддержаны показ заголовка, "
                                    u"ориентация и фон)");
                return false;
            }
            if (draft.updatePagesRepresentation || draft.updateButtonGroupRepresentation) {
                setError(error, u"«" + itemWanted +
                                    u"» — страница: это свойство пишется у группы "
                                    u"страниц или группы кнопок");
                return false;
            }
            if (draft.updateCommandSource) {
                setError(error, u"«" + itemWanted +
                                    u"» — страница: источник команд пишется у группы "
                                    u"кнопок");
                return false;
            }
            FormPageLayout props;
            if (draft.updateShowTitle) {
                props.showTitle = draft.showTitle ? 1 : 0;
            }
            if (draft.updateOrientation) {
                props.orientation = draft.orientation;
            }
            if (draft.updateBackColor) {
                props.writeBackColor = true;
                props.backColor = draft.backColor;
            }
            if (!patchFormPageLayout(item, props, error)) {
                return false;
            }
        } else if (containerKind == 3 || containerKind == 6) {
            // Pages group and button group: only the representation is
            // measured in the field-20 block (ADR-0189).
            const std::u16string unsupported =
                firstUnsupportedContainerProperty(draft, containerKind);
            if (!unsupported.empty()) {
                setError(error, u"У " +
                                    std::u16string(containerKind == 3 ? u"группы страниц"
                                                                      : u"группы кнопок") +
                                    u" свойство «" + unsupported +
                                    u"» не измерено (поддержано только представление)");
                return false;
            }
            if (draft.updatePagesRepresentation) {
                if (containerKind != 3) {
                    setError(error, u"«" + itemWanted +
                                        u"» — группа кнопок: представление закладок "
                                        u"пишется у группы страниц");
                    return false;
                }
                FormPagesLayout props;
                props.representation = draft.pagesRepresentation;
                if (!patchFormPagesLayout(item, props, error)) {
                    return false;
                }
            }
            if (draft.updateButtonGroupRepresentation) {
                if (containerKind != 6) {
                    setError(error, u"«" + itemWanted +
                                        u"» — не группа кнопок: отображение кнопок "
                                        u"пишется только у неё");
                    return false;
                }
                FormButtonGroupLayout props;
                props.representation = draft.buttonGroupRepresentation;
                if (!patchFormButtonGroupLayout(item, props, error)) {
                    return false;
                }
            }
            if (draft.updateCommandSource) {
                if (containerKind != 6) {
                    setError(error, u"«" + itemWanted +
                                        u"» — не группа кнопок: источник команд "
                                        u"пишется только у неё");
                    return false;
                }
                FormButtonGroupLayout props;
                if (!formCommandSourceNode(edit.root, draft.commandSource,
                                           &props.commandSource, error)) {
                    return false;
                }
                props.writeCommandSource = true;
                if (!patchFormButtonGroupLayout(item, props, error)) {
                    return false;
                }
            }
        } else {
            if (layout == nullptr) {
                setError(error, u"У группы «" + itemWanted + u"» нет узла макета");
                return false;
            }
            FormGroupLayout props;
            if (draft.updateOrientation) {
                props.orientation = draft.orientation;
            }
            if (draft.updateRepresentation) {
                props.representation = draft.representation;
            }
            if (draft.updateShowTitle) {
                props.showTitle = draft.showTitle ? 1 : 0;
            }
            if (draft.updateBehavior) {
                props.behavior = draft.behavior;
            }
            if (draft.updateCollapsed) {
                props.collapsed = draft.collapsed ? 1 : 0;
            }
            if (draft.updateHorizontalSpacing) {
                props.horizontalSpacing = draft.horizontalSpacing;
            }
            if (draft.updateVerticalSpacing) {
                props.verticalSpacing = draft.verticalSpacing;
            }
            if (draft.updateHorizontalAlign) {
                props.horizontalAlign = draft.horizontalAlign;
            }
            if (draft.updateVerticalAlign) {
                props.verticalAlign = draft.verticalAlign;
            }
            if (draft.updateThroughAlign) {
                props.throughAlign = draft.throughAlign;
            }
            if (draft.updateShowLeftMargin) {
                props.showLeftMargin = draft.showLeftMargin ? 1 : 0;
            }
            if (draft.updateChildItemsWidth) {
                props.childItemsWidth = draft.childItemsWidth;
            }
            if (draft.updateChildrenAlign) {
                props.childrenAlign = draft.childrenAlign;
            }
            if (draft.updateControlRepresentation) {
                props.controlRepresentation = draft.controlRepresentation;
            }
            if (draft.updateBackColor) {
                props.writeBackColor = true;
                props.backColor = draft.backColor;
            }
            if (draft.updateCollapsedTitle) {
                props.writeCollapsedTitle = true;
                props.collapsedTitle = draft.collapsedTitle;
            }
            if (draft.updateFormat) {
                props.writeFormat = true;
                props.format = draft.format;
            }
            if (draft.updateCurrentRowUse) {
                props.currentRowUse = draft.currentRowUse;
            }
            if (draft.updateTitleDataPath) {
                std::u16string code;
                if (!externalFormTitleDataPathCode(edit.document, draft.titleDataPath, &code,
                                                   error)) {
                    return false;
                }
                props.writeTitleDataPath = true;
                props.titleDataPathCode = code;
            }
            if (!patchFormGroupLayout(item, props, error)) {
                return false;
            }
            if (draft.updateBehavior) {
                // Field 11 is the old "collapsed group" flag of older platform
                // versions; it is cleared together with the behaviour.
                setIntegerChild(*layout, 11, 0);
            }
            if (draft.updatePagesRepresentation || draft.updateButtonGroupRepresentation) {
                setError(error, u"«" + itemWanted +
                                    u"» — обычная группа: представление закладок и "
                                    u"отображение кнопок пишутся у своих видов");
                return false;
            }
            if (draft.updateCommandSource) {
                setError(error, u"«" + itemWanted +
                                    u"» — обычная группа: источник команд пишется только у "
                                    u"группы кнопок");
                return false;
            }
        }
    }
    if (!draft.updateTitle && !draft.updateTooltip && !draft.updateTitleLocation &&
        !draft.updateVisible && !draft.updateEnabled && !draft.updateReadOnly &&
        !draft.updateMultiLine && !draft.updateWidth && !draft.updateHeight &&
        !draft.updateOrientation && !draft.updateRepresentation &&
        !draft.updateShowTitle && !draft.updateBehavior && !draft.updateCollapsed &&
        !draft.updateColumnsCount && !draft.updateHorizontalSpacing &&
        !draft.updateVerticalSpacing && !draft.updateHorizontalAlign &&
        !draft.updateVerticalAlign && !draft.updateGroupHorizontalAlign &&
        !draft.updateGroupVerticalAlign && !draft.updateThroughAlign &&
        !draft.updateShowLeftMargin && !draft.updateChildItemsWidth &&
        !draft.updateChildrenAlign && !draft.updateControlRepresentation &&
        !draft.updateStretch && !draft.updateToolTipRepresentation &&
        !draft.updateBackColor && !draft.updateTitleTextColor &&
        !draft.updateCollapsedTitle && !draft.titleFont.write && !draft.font.write &&
        !draft.updateShortcut && !draft.updateFormat && !draft.updateCurrentRowUse &&
        !draft.updateTitleDataPath && !draft.updatePagesRepresentation &&
        !draft.updateButtonGroupRepresentation && !draft.updateCommandSource &&
        draft.events.empty()) {
        setError(error, u"Не указаны изменения элемента формы");
        return false;
    }

    if (!draft.events.empty()) {
        const std::u16string tag = formItemEventTag(*item);
        if (tag.empty()) {
            setError(error, u"У элемента «" + itemWanted +
                                u"» события не измерены: вид записи не поддержан "
                                u"(кнопки, обычные группы и страницы событий не имеют)");
            return false;
        }
        if (!patchFormEvents(*item, draft.events, tag, false, error)) {
            return false;
        }
        if (draft.createHandlers &&
            !ensureFormHandlersInRoot(edit.root, tag, draft.events, result, error)) {
            return false;
        }
    }
    return saveExternalFormEdit(edit, result, error);
}

bool updateExternalFormGroup(const std::filesystem::path& path,
                             const v8::metadata::FormGroupUpdate& draft,
                             v8::metadata::FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string groupWanted = v8::base::trim(draft.name);
    const std::u16string newName = v8::base::trim(draft.newName);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    if (groupWanted.empty() || newName.empty() ||
        !v8::metadata::isValidCatalogName(newName, error)) {
        setError(error, u"Недопустимое новое имя группы: «" + newName + u"»");
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    if (sameText(groupWanted, u"Основная")) {
        setError(error, u"Группу «Основная» переименовывать нельзя");
        return false;
    }
    TextNode* group = findFormItemNode(edit.root, groupWanted);
    if (group == nullptr || group->children.size() < 7 ||
        group->children[0].scalar() != u"22") {
        setError(error, u"Группа «" + groupWanted + u"» не найдена");
        return false;
    }
    const int view = groupViewOf(*group);
    if (view != 3 && view != 4 && view != 5 && view != 6) {
        setError(error, u"Группа «" + groupWanted + u"» не найдена");
        return false;
    }
    if (!sameText(newName, groupWanted) && findFormItemNode(edit.root, newName) != nullptr) {
        setError(error, u"Группа «" + newName + u"» уже существует");
        return false;
    }
    const std::size_t nameIndex = formItemNameIndex(*group);
    if (nameIndex == kNoFormItemName || group->children.size() < nameIndex + 20) {
        setError(error, u"Повреждён узел группы «" + groupWanted + u"»");
        return false;
    }
    group->children[nameIndex] = TextNode{TextNode::Kind::String, newName, {}};
    // The extended tooltip is a nested node with its own name; it is matched by
    // the old name so a nested decoration (also code 12) is never mistaken for
    // it — the pairs "class UUID, item" among the group children start with
    // the very same element codes.
    const std::u16string oldTooltipName = groupWanted + u"РасширеннаяПодсказка";
    for (TextNode& child : group->children) {
        if (!child.isList() || child.children.empty() || child.children[0].scalar() != u"12" ||
            formItemNameText(child) != oldTooltipName) {
            continue;
        }
        const std::size_t tooltipNameIndex = formItemNameIndex(child);
        if (tooltipNameIndex != kNoFormItemName && tooltipNameIndex < child.children.size()) {
            child.children[tooltipNameIndex] =
                TextNode{TextNode::Kind::String, newName + u"РасширеннаяПодсказка", {}};
        }
        break;
    }
    if (!draft.title.empty()) {
        group->children[nameIndex + 1] = formItemTitle(draft.title);
    }
    return saveExternalFormEdit(edit, result, error);
}

// ---------------------------------------------------------------------------
// Public API: adding elements (groups, buttons, decorations, pages).
// ---------------------------------------------------------------------------

bool addExternalFormGroup(const std::filesystem::path& path,
                          const v8::metadata::FormGroupDraft& draft,
                          v8::metadata::FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string name = v8::base::trim(draft.name);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    if (name.empty() || !v8::metadata::isValidCatalogName(name, error)) {
        if (error != nullptr && error->empty()) {
            *error = u"Недопустимое имя группы: «" + name + u"»";
        }
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* header = edit.root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    if (findFormItemNode(edit.root, name) != nullptr) {
        setError(error, u"Элемент «" + name + u"» уже есть в форме");
        return false;
    }
    FormItemContainer container;
    if (!topLevelContainer(*header, &container)) {
        setError(error, u"В форме нет контейнера элементов");
        return false;
    }
    std::int64_t maximumId = 0;
    collectFormItemIds(*header, &maximumId);
    const std::u16string groupId = numberText(static_cast<std::uint64_t>(maximumId + 1));
    const std::u16string tooltipId = numberText(static_cast<std::uint64_t>(maximumId + 2));
    std::u16string groupText(kFormGroupTemplate);
    replaceTemplateToken(&groupText, u"GRPTIP", name + u"РасширеннаяПодсказка");
    replaceTemplateToken(&groupText, u"GRP", name);
    TextNode groupNode;
    if (!parseDocumentText(groupText, &groupNode, error)) {
        return false;
    }
    if (!patchGroupLikeNumbers(&groupNode, groupId, tooltipId, 25, error)) {
        return false;
    }
    groupNode.children[7] = formItemTitle(v8::base::trim(draft.title));
    if (draft.collapsed >= 0 && draft.behavior != 1) {
        setError(error, u"Свернуть при открытии можно только сворачиваемую группу");
        return false;
    }
    FormGroupLayout props;
    props.orientation = draft.orientation;
    props.behavior = draft.behavior;
    props.representation = draft.representation;
    props.showTitle = draft.showTitle;
    props.collapsed = draft.collapsed;
    props.horizontalSpacing = draft.horizontalSpacing;
    props.verticalSpacing = draft.verticalSpacing;
    props.horizontalAlign = draft.horizontalAlign;
    props.verticalAlign = draft.verticalAlign;
    props.throughAlign = draft.throughAlign;
    props.showLeftMargin = draft.showLeftMargin;
    props.childItemsWidth = draft.childItemsWidth;
    props.childrenAlign = draft.childrenAlign;
    props.controlRepresentation = draft.controlRepresentation;
    props.writeBackColor = draft.writeBackColor;
    props.backColor = draft.backColor;
    props.writeCollapsedTitle = draft.writeCollapsedTitle;
    props.collapsedTitle = draft.collapsedTitle;
    props.writeFormat = draft.writeFormat;
    props.format = draft.format;
    props.currentRowUse = draft.currentRowUse;
    if (draft.writeTitleDataPath) {
        std::u16string code;
        if (!externalFormTitleDataPathCode(edit.document, draft.titleDataPath, &code, error)) {
            return false;
        }
        props.writeTitleDataPath = true;
        props.titleDataPathCode = code;
    }
    if (!patchFormGroupLayout(&groupNode, props, error)) {
        return false;
    }
    FormGroupRecord record;
    record.enabled = draft.enabled;
    record.readOnly = draft.readOnly;
    record.width = draft.width;
    record.height = draft.height;
    record.horizontalStretch = draft.horizontalStretch;
    record.verticalStretch = draft.verticalStretch;
    record.toolTipRepresentation = draft.toolTipRepresentation;
    record.groupHorizontalAlign = draft.groupHorizontalAlign;
    record.groupVerticalAlign = draft.groupVerticalAlign;
    record.writeTitleTextColor = draft.writeTitleTextColor;
    record.titleTextColor = draft.titleTextColor;
    record.titleFont = draft.titleFont;
    record.writeShortcut = draft.writeShortcut;
    record.shortcut = draft.shortcut;
    if (!patchFormGroupRecord(&groupNode, record, error)) {
        return false;
    }
    if (!appendToContainer(container, kGroupsCollection, groupNode, error)) {
        return false;
    }
    return saveExternalFormEdit(edit, result, error);
}

bool addExternalFormButton(const std::filesystem::path& path,
                           const v8::metadata::FormButtonDraft& draft,
                           v8::metadata::FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string name = v8::base::trim(draft.name);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    if (name.empty() || !v8::metadata::isValidCatalogName(name, error)) {
        if (error != nullptr && error->empty()) {
            *error = u"Недопустимое имя кнопки: «" + name + u"»";
        }
        return false;
    }
    const std::u16string commandName = v8::base::trim(draft.command).empty()
                                           ? name + u"Команда"
                                           : v8::base::trim(draft.command);
    if (!v8::metadata::isValidCatalogName(commandName, error)) {
        if (error != nullptr && error->empty()) {
            *error = u"Недопустимое имя команды: «" + commandName + u"»";
        }
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* header = edit.root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    if (findFormItemNode(edit.root, name) != nullptr) {
        setError(error, u"Элемент «" + name + u"» уже есть в форме");
        return false;
    }
    if (!hasFormButtons(*header)) {
        patchHeaderForFirstButton(header);
    }
    // Button container: the form command bar, or a named usual group, page or
    // button group (ADR-0180: the button record does not depend on the
    // container, the pair gets the button class UUID).
    FormItemContainer container;
    const std::u16string containerWanted = v8::base::trim(draft.group);
    if (containerWanted.empty()) {
        const std::size_t barIndex = commandBarItemIndex(*header);
        if (barIndex == header->children.size()) {
            setError(error, u"В форме нет командной панели");
            return false;
        }
        TextNode& bar = header->children[barIndex];
        std::size_t barCount = 0;
        std::size_t barPairStart = 0;
        if (!containerLayoutOf(bar, &barCount, &barPairStart)) {
            setError(error, u"Повреждён узел командной панели формы");
            return false;
        }
        container = containerOfList(bar, barCount, barPairStart);
    } else if (!namedContainer(*header, containerWanted, {4, 5, 6}, &container)) {
        setError(error, u"«" + containerWanted +
                            u"» не группа, страница или группа кнопок: кнопка в неё не "
                            u"кладётся");
        return false;
    }
    std::int64_t maximumId = 0;
    collectFormItemIds(*header, &maximumId);
    const std::u16string buttonId = numberText(static_cast<std::uint64_t>(maximumId + 1));
    const std::u16string tooltipId = numberText(static_cast<std::uint64_t>(maximumId + 2));
    const std::u16string title =
        v8::base::trim(draft.title).empty() ? name : v8::base::trim(draft.title);
    const std::u16string action =
        v8::base::trim(draft.action).empty() ? commandName : v8::base::trim(draft.action);
    std::int64_t commandId = 0;
    if (!appendExternalFormCommand(edit, commandName, title, action, &commandId, error)) {
        return false;
    }

    std::u16string buttonText(kFormButtonTemplate);
    replaceTemplateToken(&buttonText, u"BTN_TOOLTIP", name + u"РасширеннаяПодсказка");
    replaceTemplateToken(&buttonText, u"BTN", name);
    TextNode buttonNode;
    if (!parseDocumentText(buttonText, &buttonNode, error)) {
        return false;
    }
    buttonNode.children[1].children[0] = TextNode{TextNode::Kind::Value, buttonId, {}};
    buttonNode.children[8].children[0] =
        TextNode{TextNode::Kind::Value, numberText(static_cast<std::uint64_t>(commandId)), {}};
    buttonNode.children[32].children[1].children[0] =
        TextNode{TextNode::Kind::Value, tooltipId, {}};

    if (!appendToContainer(container, kCommandBarChildCollection, buttonNode, error)) {
        return false;
    }
    // The command action is a form module procedure: 1C creates the
    // `&НаКлиенте Процедура <action>(Команда)` stub (ADR-0193).  An existing
    // procedure leaves the module unchanged.
    if (draft.createHandlers) {
        v8::metadata::FormEventEdit actionEdit;
        actionEdit.set.push_back(v8::metadata::FormEventBinding{u"Action", action});
        if (!ensureFormHandlersInRoot(edit.root, u"Command", actionEdit, result, error)) {
            return false;
        }
    }
    return saveExternalFormEdit(edit, result, error);
}

bool addExternalFormDecoration(const std::filesystem::path& path,
                               const v8::metadata::FormDecorationDraft& draft,
                               v8::metadata::FormWriteResult* result,
                               std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string name = v8::base::trim(draft.name);
    const std::u16string groupWanted = v8::base::trim(draft.group);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    if (name.empty() || !v8::metadata::isValidCatalogName(name, error)) {
        if (error != nullptr && error->empty()) {
            *error = u"Недопустимое имя надписи: «" + name + u"»";
        }
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* header = edit.root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    if (findFormItemNode(edit.root, name) != nullptr) {
        setError(error, u"Элемент «" + name + u"» уже есть в форме");
        return false;
    }
    FormItemContainer target;
    if (!groupWanted.empty()) {
        if (!namedContainer(*header, groupWanted, {4, 5}, &target)) {
            setError(error, u"«" + groupWanted +
                                u"» не группа и не страница: надпись в неё не кладётся");
            return false;
        }
    } else if (!topLevelContainer(*header, &target)) {
        setError(error, u"В форме нет контейнера элементов");
        return false;
    }
    std::int64_t maximumId = 0;
    collectFormItemIds(*header, &maximumId);
    const std::u16string decorationId = numberText(static_cast<std::uint64_t>(maximumId + 1));
    const std::u16string tooltipId = numberText(static_cast<std::uint64_t>(maximumId + 2));
    const std::u16string title =
        v8::base::trim(draft.title).empty() ? name : v8::base::trim(draft.title);
    std::u16string decorationText(kFormDecorationTemplate);
    replaceTemplateToken(&decorationText, u"DECCTX", name + u"КонтекстноеМеню");
    replaceTemplateToken(&decorationText, u"DECTIP", name + u"РасширеннаяПодсказка");
    replaceTemplateToken(&decorationText, u"DEC", name);
    // The decoration title stands in the node twice: in its own title and in
    // the title of the data reference.
    if (!replaceTemplateToken(&decorationText, u"TITLE", title) ||
        !replaceTemplateToken(&decorationText, u"TITLE", title)) {
        setError(error, u"Не разобран шаблон надписи формы");
        return false;
    }
    TextNode decorationNode;
    if (!parseDocumentText(decorationText, &decorationNode, error)) {
        return false;
    }
    if (!patchGroupLikeNumbers(&decorationNode, decorationId, tooltipId, 26, error)) {
        return false;
    }
    if (!appendToContainer(target, kDecorationCollection, decorationNode, error)) {
        return false;
    }
    return saveExternalFormEdit(edit, result, error);
}

bool addExternalFormPages(const std::filesystem::path& path,
                          const v8::metadata::FormPagesDraft& draft,
                          v8::metadata::FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string name = v8::base::trim(draft.name);
    const std::u16string groupWanted = v8::base::trim(draft.group);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    if (name.empty() || !v8::metadata::isValidCatalogName(name, error)) {
        if (error != nullptr && error->empty()) {
            *error = u"Недопустимое имя группы страниц: «" + name + u"»";
        }
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* header = edit.root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    if (findFormItemNode(edit.root, name) != nullptr) {
        setError(error, u"Элемент «" + name + u"» уже есть в форме");
        return false;
    }
    FormItemContainer container;
    if (!groupWanted.empty()) {
        if (!namedContainer(*header, groupWanted, {4, 5}, &container)) {
            setError(error, u"«" + groupWanted +
                                u"» не группа и не страница: страницы в неё не кладутся");
            return false;
        }
    } else if (!topLevelContainer(*header, &container)) {
        setError(error, u"В форме нет контейнера элементов");
        return false;
    }
    std::int64_t maximumId = 0;
    collectFormItemIds(*header, &maximumId);
    const std::u16string pagesId = numberText(static_cast<std::uint64_t>(maximumId + 1));
    const std::u16string tooltipId = numberText(static_cast<std::uint64_t>(maximumId + 2));
    std::u16string pagesText(kFormPagesTemplate);
    replaceTemplateToken(&pagesText, u"PGTIP", name + u"РасширеннаяПодсказка");
    replaceTemplateToken(&pagesText, u"PG", name);
    TextNode pagesNode;
    if (!parseDocumentText(pagesText, &pagesNode, error)) {
        return false;
    }
    if (!patchGroupLikeNumbers(&pagesNode, pagesId, tooltipId, 25, error)) {
        return false;
    }
    pagesNode.children[7] = formItemTitle(v8::base::trim(draft.title));
    if (!appendToContainer(container, kGroupsCollection, pagesNode, error)) {
        return false;
    }
    return saveExternalFormEdit(edit, result, error);
}

bool addExternalFormPage(const std::filesystem::path& path,
                         const v8::metadata::FormPageDraft& draft,
                         v8::metadata::FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string pagesWanted = v8::base::trim(draft.pages);
    const std::u16string name = v8::base::trim(draft.name);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    if (name.empty() || !v8::metadata::isValidCatalogName(name, error)) {
        if (error != nullptr && error->empty()) {
            *error = u"Недопустимое имя страницы: «" + name + u"»";
        }
        return false;
    }
    if (pagesWanted.empty()) {
        setError(error, u"Не указана группа страниц");
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* header = edit.root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    if (findFormItemNode(edit.root, name) != nullptr) {
        setError(error, u"Элемент «" + name + u"» уже есть в форме");
        return false;
    }
    FormItemContainer container;
    if (!namedContainer(*header, pagesWanted, {3}, &container)) {
        setError(error, u"«" + pagesWanted +
                            u"» не группа страниц: страница в неё не кладётся");
        return false;
    }
    std::int64_t maximumId = 0;
    collectFormItemIds(*header, &maximumId);
    const std::u16string pageId = numberText(static_cast<std::uint64_t>(maximumId + 1));
    const std::u16string tooltipId = numberText(static_cast<std::uint64_t>(maximumId + 2));
    std::u16string pageText(kFormPageTemplate);
    replaceTemplateToken(&pageText, u"PGTIP", name + u"РасширеннаяПодсказка");
    replaceTemplateToken(&pageText, u"PG", name);
    TextNode pageNode;
    if (!parseDocumentText(pageText, &pageNode, error)) {
        return false;
    }
    if (!patchGroupLikeNumbers(&pageNode, pageId, tooltipId, 25, error)) {
        return false;
    }
    pageNode.children[7] = formItemTitle(v8::base::trim(draft.title));
    if (!appendToContainer(container, kGroupsCollection, pageNode, error)) {
        return false;
    }
    return saveExternalFormEdit(edit, result, error);
}

// ---------------------------------------------------------------------------
// Public API: removing and reordering items, moving fields between containers.
// ---------------------------------------------------------------------------

bool removeExternalFormItem(const std::filesystem::path& path,
                            const v8::metadata::FormItemDelete& draft,
                            v8::metadata::FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string name = v8::base::trim(draft.name);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* header = edit.root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    if (name == u"ФормаКоманднаяПанель") {
        setError(error, u"Командную панель формы удалить нельзя");
        return false;
    }
    FormItemLocation location;
    if (!locateFormItem(*header, name, &location)) {
        setError(error, u"Элемент «" + name + u"» не найден");
        return false;
    }
    if (!location.list->children[location.countIndex].isInteger()) {
        setError(error, u"Повреждён счётчик элементов формы");
        return false;
    }
    const std::int64_t count = location.list->children[location.countIndex].toInteger();
    if (count <= 0 || location.itemIndex == 0) {
        setError(error, u"Повреждён контейнер элемента «" + name + u"»");
        return false;
    }
    location.list->children.erase(
        location.list->children.begin() + static_cast<std::ptrdiff_t>(location.itemIndex - 1),
        location.list->children.begin() + static_cast<std::ptrdiff_t>(location.itemIndex + 1));
    location.list->children[location.countIndex] = TextNode{
        TextNode::Kind::Value, numberText(static_cast<std::uint64_t>(count - 1)), {}};
    if (!hasFormButtons(*header)) {
        unpatchHeaderAfterLastButton(header);
    }
    return saveExternalFormEdit(edit, result, error);
}

bool moveExternalFormItem(const std::filesystem::path& path,
                          const v8::metadata::FormItemMove& draft,
                          v8::metadata::FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string name = v8::base::trim(draft.name);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    if (draft.offset == 0) {
        setError(error, u"Смещение равно нулю");
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* header = edit.root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    FormItemLocation location;
    if (!locateFormItem(*header, name, &location)) {
        setError(error, u"Элемент «" + name + u"» не найден");
        return false;
    }
    if (!location.list->children[location.countIndex].isInteger()) {
        setError(error, u"Повреждён счётчик элементов формы");
        return false;
    }
    const std::int64_t count = location.list->children[location.countIndex].toInteger();
    if (location.itemIndex == 0) {
        setError(error, u"Повреждён контейнер элемента «" + name + u"»");
        return false;
    }
    const std::int64_t position = static_cast<std::int64_t>(
        (location.itemIndex - 1 - location.pairStart) / 2);
    const std::int64_t target = position + draft.offset;
    if (position < 0 || position >= count) {
        setError(error, u"Повреждён контейнер элемента «" + name + u"»");
        return false;
    }
    if (target < 0 || target >= count) {
        setError(error, u"Элемент «" + name + u"» уже на краю порядка");
        return false;
    }
    const std::size_t first = location.pairStart + static_cast<std::size_t>(position) * 2;
    const std::size_t second = location.pairStart + static_cast<std::size_t>(target) * 2;
    for (std::size_t i = 0; i < 2; ++i) {
        std::swap(location.list->children[first + i], location.list->children[second + i]);
    }
    return saveExternalFormEdit(edit, result, error);
}

bool moveExternalFormFieldToGroup(const std::filesystem::path& path,
                                  const v8::metadata::FormFieldGroupMove& draft,
                                  v8::metadata::FormWriteResult* result,
                                  std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string fieldWanted = v8::base::trim(draft.field);
    const std::u16string groupWanted = v8::base::trim(draft.group);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* header = edit.root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    // Source and destination are looked up in the whole tree: fields usually
    // live in «Основная», pages — inside a pages group, so a top-level-only
    // search finds neither.
    FormItemLocation source;
    if (!locateFormItem(*header, fieldWanted, &source)) {
        setError(error, u"Поле «" + fieldWanted + u"» не найдено");
        return false;
    }
    const TextNode& found = source.list->children[source.itemIndex];
    if (!isItemList(found) || found.children.size() <= 6 ||
        found.children[0].scalar() != u"37") {
        setError(error, u"«" + fieldWanted + u"» — не поле ввода");
        return false;
    }
    FormItemContainer destination;
    if (!namedContainer(*header, groupWanted, {4, 5}, &destination)) {
        describeWrongContainer(*header, groupWanted, error);
        return false;
    }
    if (destination.list == source.list) {
        setError(error, u"Поле «" + fieldWanted + u"» уже в «" + groupWanted + u"»");
        return false;
    }
    if (source.itemIndex == 0 || !source.list->children[source.countIndex].isInteger() ||
        source.list->children[source.countIndex].toInteger() <= 0 ||
        !source.list->children[source.itemIndex - 1].isGuid()) {
        setError(error, u"Повреждён контейнер поля «" + fieldWanted + u"»");
        return false;
    }
    // Moving is detaching and appending by the same rules as removeFormItem
    // and addFormDecoration: the "class UUID, element" pair leaves the source
    // with the counter decreased and is appended last to the destination.
    TextNode detached;
    std::u16string classUuid;
    if (!detachFormItem(source, &detached, &classUuid, error)) {
        return false;
    }
    // Header nodes shifted after the removal: look the destination up again.
    FormItemContainer target;
    if (!namedContainer(*header, groupWanted, {4, 5}, &target)) {
        setError(error, u"«" + groupWanted + u"» исчезла после переноса поля");
        return false;
    }
    if (!appendToContainer(target, classUuid, detached, error)) {
        return false;
    }
    return saveExternalFormEdit(edit, result, error);
}

bool moveExternalFormFieldOutOfGroup(const std::filesystem::path& path,
                                     const v8::metadata::FormFieldGroupOut& draft,
                                     v8::metadata::FormWriteResult* result,
                                     std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string fieldWanted = v8::base::trim(draft.field);
    const std::u16string groupWanted = v8::base::trim(draft.group);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* header = edit.root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    FormItemLocation source;
    if (!locateFormItem(*header, fieldWanted, &source)) {
        setError(error, u"Поле «" + fieldWanted + u"» не найдено");
        return false;
    }
    const TextNode& found = source.list->children[source.itemIndex];
    if (!isItemList(found) || found.children.size() <= 6 ||
        found.children[0].scalar() != u"37") {
        setError(error, u"«" + fieldWanted + u"» — не поле ввода");
        return false;
    }
    FormItemContainer top;
    if (!topLevelContainer(*header, &top)) {
        setError(error, u"В форме не найдено место для элементов верхнего уровня");
        return false;
    }
    if (top.list == source.list) {
        setError(error, u"Поле «" + fieldWanted + u"» уже на верхнем уровне формы");
        return false;
    }
    if (!groupWanted.empty()) {
        FormItemContainer named;
        if (!namedContainer(*header, groupWanted, {4, 5}, &named)) {
            describeWrongContainer(*header, groupWanted, error);
            return false;
        }
        if (named.list != source.list) {
            setError(error, u"Поле «" + fieldWanted + u"» не в «" + groupWanted + u"»");
            return false;
        }
    }
    TextNode detached;
    std::u16string classUuid;
    if (!detachFormItem(source, &detached, &classUuid, error)) {
        return false;
    }
    FormItemContainer target;
    if (!topLevelContainer(*header, &target)) {
        setError(error, u"В форме не найдено место для элементов верхнего уровня");
        return false;
    }
    if (!appendToContainer(target, classUuid, detached, error)) {
        return false;
    }
    return saveExternalFormEdit(edit, result, error);
}

bool moveExternalFormFieldInGroup(const std::filesystem::path& path,
                                  const v8::metadata::FormFieldGroupReorder& draft,
                                  v8::metadata::FormWriteResult* result,
                                  std::u16string* error) {
    if (result != nullptr) {
        *result = v8::metadata::FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string groupWanted = v8::base::trim(draft.group);
    const std::u16string fieldWanted = v8::base::trim(draft.field);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    if (draft.offset == 0) {
        setError(error, u"Смещение равно нулю");
        return false;
    }
    ExternalFormEdit edit;
    if (!loadExternalFormForEdit(path, formWanted, &edit, error)) {
        return false;
    }
    TextNode* header = edit.root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    // The reorder target is a group or page anywhere in the tree: a page lives
    // inside a pages group, not on the top level.
    FormItemContainer container;
    if (!namedContainer(*header, groupWanted, {4, 5}, &container)) {
        describeWrongContainer(*header, groupWanted, error);
        return false;
    }
    if (!container.list->children[container.countIndex].isInteger()) {
        setError(error, u"Повреждён счётчик элементов «" + groupWanted + u"»");
        return false;
    }
    const std::int64_t count = container.list->children[container.countIndex].toInteger();
    // Only direct fields are reordered among the pairs; decorations and other
    // neighbours stay where they are.
    std::vector<std::size_t> fields;
    for (std::int64_t i = 0; i < count; ++i) {
        const std::size_t itemIndex =
            container.pairStart + static_cast<std::size_t>(i) * 2 + 1;
        if (itemIndex >= container.list->children.size()) {
            break;
        }
        const TextNode& item = container.list->children[itemIndex];
        if (isItemList(item) && item.children.size() > 6 &&
            item.children[0].scalar() == u"37") {
            fields.push_back(itemIndex);
        }
    }
    if (fields.empty()) {
        setError(error, u"В «" + groupWanted + u"» нет полей");
        return false;
    }
    std::size_t target = fields.size();
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (formItemNameText(container.list->children[fields[i]]) == fieldWanted) {
            target = i;
            break;
        }
    }
    if (target == fields.size()) {
        setError(error, u"Поле «" + fieldWanted + u"» не найдено в «" + groupWanted + u"»");
        return false;
    }
    const int destination = static_cast<int>(target) + draft.offset;
    if (destination < 0 || destination >= static_cast<int>(fields.size())) {
        setError(error, u"Поле «" + fieldWanted + u"» уже " +
                            (draft.offset < 0 ? u"первое" : u"последнее") + u" в «" +
                            groupWanted + u"»");
        return false;
    }
    // Whole pairs are swapped: the element moves with its class UUID and the
    // counter stays unchanged.
    const std::size_t first = fields[target] - 1;
    const std::size_t second = fields[static_cast<std::size_t>(destination)] - 1;
    for (std::size_t i = 0; i < 2; ++i) {
        std::swap(container.list->children[first + i], container.list->children[second + i]);
    }
    return saveExternalFormEdit(edit, result, error);
}

// Helpers shared with the older field/table inserters in external_object.cpp.
// They are defined after the anonymous helpers of this file so both see the
// same name-index and command-bar rules as the main form payload editor.
namespace external_form_detail {

std::optional<std::size_t> externalFormGroupIndex(const TextNode& header,
                                                  std::u16string_view name) {
    for (std::size_t i = 0; i < header.children.size(); ++i) {
        const TextNode& child = header.children[i];
        if (!isItemList(child) || !child.children[0].isInteger() ||
            child.children[0].toInteger() != 22) {
            continue;
        }
        if (formItemNameText(child) == name) {
            return i;
        }
    }
    return std::nullopt;
}

bool externalFormTopLevelCountIndex(const TextNode& header, std::size_t* countIndex) {
    if (countIndex == nullptr) {
        return false;
    }
    const std::size_t bar = commandBarItemIndex(header);
    if (bar != header.children.size() && bar + 1 < header.children.size() &&
        header.children[bar + 1].isInteger()) {
        *countIndex = bar + 1;
        return true;
    }
    for (std::size_t i = 2; i < header.children.size(); ++i) {
        const TextNode& child = header.children[i];
        if (!isItemList(child)) {
            continue;
        }
        if (child.children[0].isInteger() && child.children[0].toInteger() == 22 &&
            formItemKindBeforeName(child) == 9) {
            continue;
        }
        if (header.children[i - 2].isInteger()) {
            *countIndex = i - 2;
            return true;
        }
    }
    return false;
}

} // namespace external_form_detail
