#include "v8/metadata/form_events.h"

#include <array>

#include "v8/base/string_utils.h"

namespace v8::metadata {
namespace {

/// GUID события платформы ↔ имя из `Form.xml` + вид элемента, на котором
/// событие встречается.  Вид нужен только для обратного перевода (имя → GUID):
/// одно и то же имя бывает у разных элементов с разными GUID-ами — `Click` у
/// кнопки, надписи-поля и декорации, `ChoiceProcessing` у формы и у поля.
struct EventRow {
    const char16_t* tag;
    const char16_t* event;
    const char16_t* guid;
};

/// Замер 8.3.27 на УТ 11.5.22 (ADR-0191): 9 853 записи обработчиков в 23 формах
/// разного вида — конфликтов среди событий элементов нет; у событий самой формы
/// два GUID-а для `BeforeWrite`/`BeforeWriteAtServer` (формы документов
/// отличаются от остальных).
constexpr EventRow kEventRows[] = {
    {u"CalendarField", u"OnPeriodOutput", u"1490ede6-6f33-4c6d-b971-53b2541331ea"},
    {u"CalendarField", u"Selection", u"2feb1ee9-b750-4352-bb4c-67ba1c608dc6"},
    {u"CheckBoxField", u"OnChange", u"fe115cc8-9e33-4684-a166-bd5136fe7a9f"},
    {u"ExtendedTooltip", u"URLProcessing", u"d710ea07-5c96-4c43-ab6e-e138d3653780"},
    {u"Form", u"AfterWrite", u"047d4d09-961c-4bdc-8519-eef10674c35b"},
    {u"Form", u"AfterWriteAtServer", u"213d1900-dcad-4616-9f20-3f077156a40f"},
    {u"Form", u"BeforeClose", u"52dbb775-1631-4fd5-8c55-1615b5881dac"},
    {u"Form", u"BeforeLoadDataFromSettingsAtServer", u"e773807c-0c0c-4689-a093-231ddcd6409f"},
    {u"Form", u"BeforeLoadUserSettingsAtServer", u"40925042-2517-455b-a600-d68282829334"},
    {u"Form", u"BeforeLoadVariantAtServer", u"1dd89674-8b50-4240-9899-e3426b79cb02"},
    {u"Form", u"BeforeWrite", u"8a5894c9-d2ff-4c1d-b433-89cc352bbfbc"},
    {u"Form", u"BeforeWrite", u"9cc34712-da5f-4faa-a653-343d2085fbe8"},
    {u"Form", u"BeforeWriteAtServer", u"8f42e083-be92-4102-b1f0-fa58452c1a63"},
    {u"Form", u"BeforeWriteAtServer", u"bf0ac0e1-bcbb-4dfe-8fc4-0b1923b461a6"},
    {u"Form", u"ChoiceProcessing", u"1d632984-de3c-4b4b-ad9f-d69682a10182"},
    {u"Form", u"ExternalEvent", u"5426e344-5740-4f23-99c1-99179a200dc5"},
    {u"Form", u"FillCheckProcessingAtServer", u"e73d6384-49d2-4885-a752-a674d6ff7742"},
    {u"Form", u"NavigationProcessing", u"93dfba16-26db-46f8-acb5-4f92f50c855f"},
    {u"Form", u"NewWriteProcessing", u"3b644f4f-055f-4808-bdc6-a50ce895e4d9"},
    {u"Form", u"NotificationProcessing", u"3699f6a3-9a2a-4c82-a775-6ff4824a08ca"},
    {u"Form", u"OnChangeDisplaySettings", u"b98da5a8-349c-4159-a6a8-17a34ceb10ec"},
    {u"Form", u"OnClose", u"ca21cd18-35b2-4281-b5c8-016ecc8da8ac"},
    {u"Form", u"OnCreateAtServer", u"9f2e5ddb-3492-4f5d-8f0d-416b8d1d5c5b"},
    {u"Form", u"OnLoadDataFromSettingsAtServer", u"79cea13e-f6fb-4483-905d-713326405771"},
    {u"Form", u"OnLoadUserSettingsAtServer", u"7b15b3db-1cd0-4e1d-a74b-2c972c9e2226"},
    {u"Form", u"OnLoadVariantAtServer", u"87ce636e-9de6-4e42-9395-f0f189d08397"},
    {u"Form", u"OnMainServerAvailabilityChange", u"d6b86f20-722b-4fe6-83fa-85c6aa4c1fe5"},
    {u"Form", u"OnOpen", u"3ccc650e-f631-4cae-8e33-3eaac610b5f9"},
    {u"Form", u"OnReadAtServer", u"390d5e4b-e732-4c88-8748-9e211a416984"},
    {u"Form", u"OnReopen", u"6b3175a5-c143-4179-a670-ef231dc0a688"},
    {u"Form", u"OnSaveDataInSettingsAtServer", u"1952a54f-35ad-4928-902f-df212ab38ca3"},
    {u"Form", u"OnSaveUserSettingsAtServer", u"961ee7c6-0327-422b-adcb-97a90c46753d"},
    {u"Form", u"OnSaveVariantAtServer", u"499bb7af-6262-4de4-819f-ef264d1a20ec"},
    {u"Form", u"OnUpdateUserSettingSetAtServer", u"d817bccf-504e-4133-a79a-dd16e3a4df73"},
    {u"Form", u"OnWriteAtServer", u"c1bc0d3e-d35e-4207-a06b-ece68ed25314"},
    {u"Form", u"URLGetProcessing", u"674956b3-e469-4fdc-acf5-24ebf88cf7ab"},
    {u"Form", u"URLListGetProcessing", u"44498116-1641-4bfa-ae33-86e53c205797"},
    {u"Form", u"URLProcessing", u"e0cd9bdf-88fa-428c-9f1f-86f7f73b11e2"},
    {u"FormattedDocumentField", u"OnChange", u"fe115cc8-9e33-4684-a166-bd5136fe7a9f"},
    {u"GraphicalSchemaField", u"OnActivate", u"83c14f85-ab1f-4c77-bd3b-81970b72543b"},
    {u"GraphicalSchemaField", u"Selection", u"3c3da18f-fc18-4f77-8c2d-96c25bec40a5"},
    {u"HTMLDocumentField", u"DocumentComplete", u"53325f0c-b112-4c44-ab12-5d1ee0b1f07b"},
    {u"HTMLDocumentField", u"OnClick", u"da8dfb86-c5d1-4e35-a8a4-01b167a60ad3"},
    {u"InputField", u"AutoComplete", u"178a97c4-0ffe-4fcc-93e6-505369939da5"},
    {u"InputField", u"ChoiceProcessing", u"f72043b8-2d79-414e-bc4e-3972fe9dbca1"},
    {u"InputField", u"Clearing", u"b50dc41b-c15a-4ebe-a17f-d01e51c47de6"},
    {u"InputField", u"Creating", u"aeba313d-c467-44b3-b4a2-956340932c8f"},
    {u"InputField", u"EditTextChange", u"14256303-d2b7-4a58-bfab-e77493d10a59"},
    {u"InputField", u"OnChange", u"fe115cc8-9e33-4684-a166-bd5136fe7a9f"},
    {u"InputField", u"Opening", u"ac5a9c5a-5f1d-4fc5-b88c-a187038c16d1"},
    {u"InputField", u"StartChoice", u"1960479b-4d89-4eba-8b39-0aa802020558"},
    {u"InputField", u"StartListChoice", u"b3b65989-73ac-4db3-b6cb-398cb41a062f"},
    {u"InputField", u"TextEditEnd", u"c331eb1b-d32b-4533-844c-1276600b64e3"},
    {u"InputField", u"Tuning", u"70636369-514c-4662-977e-1c3976c9756c"},
    {u"LabelDecoration", u"Click", u"11707a99-4eb9-4373-bc8c-84891483a034"},
    {u"LabelDecoration", u"URLProcessing", u"d710ea07-5c96-4c43-ab6e-e138d3653780"},
    {u"LabelField", u"Click", u"eba5f295-c611-4dd9-84b5-22911ad60c53"},
    {u"LabelField", u"URLProcessing", u"509eca20-d6e4-4fef-a0f8-3a6b44c64178"},
    {u"Pages", u"OnCurrentPageChange", u"526c501f-ed3f-4db4-8731-fd0324707501"},
    {u"PictureDecoration", u"Click", u"9874537f-454c-40ae-83e9-3b9cefbc6d08"},
    {u"PictureField", u"Click", u"996b8c30-7a89-4973-8d56-2c9ce2976695"},
    {u"RadioButtonField", u"OnChange", u"fe115cc8-9e33-4684-a166-bd5136fe7a9f"},
    {u"SpreadSheetDocumentField", u"AdditionalDetailProcessing", u"0b8dc702-d001-4637-a215-9f35613e096c"},
    {u"SpreadSheetDocumentField", u"BeforePrint", u"61455593-0982-4415-bc2e-2e8722a7abd0"},
    {u"SpreadSheetDocumentField", u"BeforeWrite", u"b7646583-04d3-4905-8f04-8985914bd1b7"},
    {u"SpreadSheetDocumentField", u"DetailProcessing", u"2988b2a5-c887-4928-94ae-5d0c9c31e999"},
    {u"SpreadSheetDocumentField", u"Drag", u"8ad48496-8d0b-4f6c-ae48-99d95227884b"},
    {u"SpreadSheetDocumentField", u"OnActivate", u"2042ec93-3108-4190-b767-ec6c10dd9ff4"},
    {u"SpreadSheetDocumentField", u"OnChangeAreaContent", u"411a4578-276c-4f4a-b56a-b3b01181c997"},
    {u"SpreadSheetDocumentField", u"Selection", u"22287505-97d8-4258-a318-209e2493f7eb"},
    {u"Table", u"AfterDeleteRow", u"de65638d-a806-4a76-bc10-f62bbc86e0e7"},
    {u"Table", u"BeforeAddRow", u"2391e7b8-7235-45d7-ab7e-6ff3dc086396"},
    {u"Table", u"BeforeCollapse", u"a7a9dc42-29b6-4c5b-8980-6d0b87149bdd"},
    {u"Table", u"BeforeDeleteRow", u"2ccfdec5-583d-4eca-8319-e55de492665a"},
    {u"Table", u"BeforeLoadUserSettingsAtServer", u"c41e7b98-098c-433e-8ac3-56ec2a2c49e2"},
    {u"Table", u"BeforeEditEnd", u"4d88756d-bad4-4fde-92e1-c1f1402ac6b2"},
    {u"Table", u"BeforeExpand", u"7c39b7bc-db0f-4410-9d98-8e5b7896995e"},
    {u"Table", u"BeforeRowChange", u"ab930362-ff94-4dcb-ad16-188805d23e3c"},
    {u"Table", u"ChoiceProcessing", u"8bfdb5eb-62dc-4851-8a2c-e983526356bf"},
    {u"Table", u"Drag", u"8ad48496-8d0b-4f6c-ae48-99d95227884b"},
    {u"Table", u"DragCheck", u"0d644ff6-443b-4390-86fa-7f9105e42711"},
    {u"Table", u"DragEnd", u"cb286ab3-3a1c-40d2-a232-6e64f624ccec"},
    {u"Table", u"DragStart", u"6d4d6747-a823-4f61-ab31-a426572f2c6c"},
    {u"Table", u"NewWriteProcessing", u"ce67decf-16b8-4d61-b347-4e6a063580dc"},
    {u"Table", u"OnActivateCell", u"f228b12f-d892-4925-b338-695617357b32"},
    {u"Table", u"OnActivateField", u"6e973761-8683-47fa-a609-4e230950294d"},
    {u"Table", u"OnActivateRow", u"60edb81d-887b-478e-94ee-7fef2b13393d"},
    {u"Table", u"OnChange", u"fe115cc8-9e33-4684-a166-bd5136fe7a9f"},
    {u"Table", u"OnCurrentParentChange", u"2971b9a9-1724-4f34-aaa4-f3db584c3ca0"},
    {u"Table", u"OnEditEnd", u"01d80ddd-dce5-4db3-beb5-f63c97cb05b9"},
    {u"Table", u"OnGetDataAtServer", u"97365900-eadf-4dfd-a9aa-fbb9ecabd079"},
    {u"Table", u"OnLoadUserSettingsAtServer", u"336b3ee5-d67f-4651-b098-e2c53f8317e2"},
    {u"Table", u"OnStartEdit", u"b3c10170-c5ff-4cba-b537-679e1c872b45"},
    {u"Table", u"RefreshRequestProcessing", u"ff33c4d6-a0db-4906-992e-37b3f44cd97a"},
    {u"Table", u"Selection", u"1282f000-23b6-4887-87f4-9e8e79db3d32"},
    {u"Table", u"OnUpdateUserSettingSetAtServer", u"e91128e6-621d-4dc8-b12e-bd65aeb37e2d"},
    {u"Table", u"ValueChoice", u"0d8cf5b0-55eb-4d1e-960a-22c160210945"},
    {u"TextDocumentField", u"OnChange", u"fe115cc8-9e33-4684-a166-bd5136fe7a9f"},
    {u"TrackBarField", u"OnChange", u"fe115cc8-9e33-4684-a166-bd5136fe7a9f"},
    {u"InputField", u"MultipleValueOpening", u"e6e68c5f-dc83-43c1-b6ca-438be00b77c1"},
};

/// Запись набора обработчиков: `{n, (GUID, "обработчик")×n, 1, 0, (GUID, 0, 1)×n}`.
bool strictEventRecord(const cf::TextNode& node) {
    if (!node.isList() || node.children.empty()) {
        return false;
    }
    const cf::TextNode& count = node.children[0];
    if (!count.isInteger()) {
        return false;
    }
    const std::int64_t events = count.toInteger();
    if (events < 0) {
        return false;
    }
    const std::size_t n = static_cast<std::size_t>(events);
    if (node.children.size() != 5 * n + 3) {
        return false;
    }
    for (std::size_t i = 0; i < n; ++i) {
        const cf::TextNode& guid = node.children[1 + 2 * i];
        const cf::TextNode& handler = node.children[2 + 2 * i];
        if (!guid.isGuid() || !handler.isString() || handler.value.empty()) {
            return false;
        }
    }
    const cf::TextNode& first = node.children[2 * n + 1];
    const cf::TextNode& second = node.children[2 * n + 2];
    if (!first.isInteger() || first.toInteger() != 1) {
        return false;
    }
    if (!second.isInteger() || second.toInteger() != 0) {
        return false;
    }
    for (std::size_t i = 0; i < n; ++i) {
        const cf::TextNode& guid = node.children[2 * n + 3 + 3 * i];
        if (!guid.isGuid() || guid.normalizedGuid() != node.children[1 + 2 * i].normalizedGuid()) {
            return false;
        }
        if (!node.children[2 * n + 4 + 3 * i].isInteger()
            || node.children[2 * n + 4 + 3 * i].toInteger() != 0) {
            return false;
        }
        if (!node.children[2 * n + 5 + 3 * i].isInteger()
            || node.children[2 * n + 5 + 3 * i].toInteger() != 1) {
            return false;
        }
    }
    return true;
}

/// Мягкая проверка для чтения: у записей платформы хвост всегда совпадает, но
/// форму могла писать и другая сборка.  Пары `GUID` + строка подряд в записи
/// формы больше нигде не встречаются, поэтому начала записи достаточно.
bool looseEventRecord(const cf::TextNode& node) {
    if (!node.isList() || node.children.size() < 3) {
        return false;
    }
    const cf::TextNode& count = node.children[0];
    if (!count.isInteger()) {
        return false;
    }
    const std::int64_t events = count.toInteger();
    if (events < 1) {
        return false;
    }
    const std::size_t n = static_cast<std::size_t>(events);
    if (node.children.size() < 2 * n + 1) {
        return false;
    }
    for (std::size_t i = 0; i < n; ++i) {
        const cf::TextNode& guid = node.children[1 + 2 * i];
        const cf::TextNode& handler = node.children[2 + 2 * i];
        if (!guid.isGuid() || !handler.isString() || handler.value.empty()) {
            return false;
        }
    }
    return true;
}

/// Узел вложенного элемента формы (`.0` — код вида, `.1` — ссылка `{номер,
/// GUID коллекции}`): его обработчики принадлежат ему, а не родителю.
bool isElementNode(const cf::TextNode& node) {
    if (!node.isList() || node.children.size() < 2) {
        return false;
    }
    if (!node.children[0].isInteger()) {
        return false;
    }
    const cf::TextNode& reference = node.children[1];
    if (!reference.isList() || reference.children.size() != 2) {
        return false;
    }
    return reference.children[1].isGuid();
}

void collectEvents(const cf::TextNode& node, int depth,
                   std::vector<FormEventBinding>* out) {
    // Сначала записи самого узла, потом вложенных: у поля ввода `OnChange`
    // лежит в узле элемента, а выбор и очистка — в узле расположения, и в
    // XML-выгрузке `OnChange` идёт первым.
    for (const cf::TextNode& child : node.children) {
        if (child.isList() && (strictEventRecord(child) || looseEventRecord(child))) {
            appendFormEventRecord(child, out);
        }
    }
    // Дальше — только на один уровень: записи лежат в узле элемента и в узле
    // расположения (два уровня от элемента), глубже начинаются вложенные
    // элементы (контекстное меню, расширенная подсказка) со своими событиями.
    if (depth >= 1) {
        return;
    }
    for (const cf::TextNode& child : node.children) {
        if (!child.isList()) {
            continue;
        }
        if (strictEventRecord(child) || looseEventRecord(child)) {
            continue;
        }
        if (isElementNode(child)) {
            continue;
        }
        collectEvents(child, depth + 1, out);
    }
}

cf::TextNode guidNode(const std::u16string& guid) {
    cf::TextNode node;
    node.kind = cf::TextNode::Kind::Value;
    node.value = guid;
    return node;
}

cf::TextNode textNode(const std::u16string& text) {
    cf::TextNode node;
    node.kind = cf::TextNode::Kind::String;
    node.value = text;
    return node;
}

std::u16string numberText(std::int64_t value) {
    return v8::base::fromUtf8(std::to_string(value));
}

cf::TextNode integerNode(std::int64_t value) {
    cf::TextNode node;
    node.kind = cf::TextNode::Kind::Value;
    node.value = numberText(value);
    return node;
}


/// Директива и параметры процедуры-обработчика — то, что Конфигуратор пишет в
/// заготовку рядом с объявлением.  Замер 8.3.27 на корпусе УТ 11.5.22
/// (ADR-0193): 4 606 форм, 42 622 обработчика, 106 сочетаний «вид элемента +
/// событие».  Для сочетания взят вариант, который встречается в корпусе чаще
/// остальных; директива решает, где выполняется обработчик (у `OnGetDataAtServer`
/// таблицы — `&НаСервереБезКонтекста`), поэтому берётся из замера, а не угадывается.
struct HandlerRow {
    const char16_t* tag;
    const char16_t* event;
    const char16_t* directive;
    const char16_t* parameters;
};

constexpr HandlerRow kHandlerRows[] = {
    {u"CalendarField", u"OnChange", u"НаКлиенте", u"Элемент"},
    {u"CalendarField", u"OnPeriodOutput", u"НаКлиенте", u"Элемент, ОформлениеПериода"},
    {u"CalendarField", u"Selection", u"НаКлиенте", u"Элемент, ВыбраннаяДата"},
    {u"CheckBoxField", u"OnChange", u"НаКлиенте", u"Элемент"},
    // Действие команды формы (<Command><Action>) — обработчик команды, а не
    // событие элемента: 15 042 из 15 307 в корпусе — &НаКлиенте Процедура(Команда).
    {u"Command", u"Action", u"НаКлиенте", u"Команда"},
    {u"ExtendedTooltip", u"Click", u"НаКлиенте", u"Элемент"},
    {u"ExtendedTooltip", u"URLProcessing", u"НаКлиенте", u"Элемент, НавигационнаяСсылкаФорматированнойСтроки, СтандартнаяОбработка"},
    {u"Form", u"AfterWrite", u"НаКлиенте", u"ПараметрыЗаписи"},
    {u"Form", u"AfterWriteAtServer", u"НаСервере", u"ТекущийОбъект, ПараметрыЗаписи"},
    {u"Form", u"BeforeClose", u"НаКлиенте", u"Отказ, ЗавершениеРаботы, ТекстПредупреждения, СтандартнаяОбработка"},
    {u"Form", u"BeforeLoadDataFromSettingsAtServer", u"НаСервере", u"Настройки"},
    {u"Form", u"BeforeLoadUserSettingsAtServer", u"НаСервере", u"НовыеПользовательскиеНастройкиКД"},
    {u"Form", u"BeforeLoadVariantAtServer", u"НаСервере", u"НовыеНастройкиКД"},
    {u"Form", u"BeforeWrite", u"НаКлиенте", u"Отказ, ПараметрыЗаписи"},
    {u"Form", u"BeforeWriteAtServer", u"НаСервере", u"Отказ, ТекущийОбъект, ПараметрыЗаписи"},
    {u"Form", u"ChoiceProcessing", u"НаКлиенте", u"ВыбранноеЗначение, ИсточникВыбора"},
    {u"Form", u"ExternalEvent", u"НаКлиенте", u"Источник, Событие, Данные"},
    {u"Form", u"FillCheckProcessingAtServer", u"НаСервере", u"Отказ, ПроверяемыеРеквизиты"},
    {u"Form", u"NavigationProcessing", u"НаКлиенте", u"ОбъектПерехода, СтандартнаяОбработка"},
    {u"Form", u"NewWriteProcessing", u"НаКлиенте", u"НовыйОбъект, Источник, СтандартнаяОбработка"},
    {u"Form", u"NotificationProcessing", u"НаКлиенте", u"ИмяСобытия, Параметр, Источник"},
    {u"Form", u"OnChangeDisplaySettings", u"НаКлиенте", u""},
    {u"Form", u"OnClose", u"НаКлиенте", u"ЗавершениеРаботы"},
    {u"Form", u"OnCreateAtServer", u"НаСервере", u"Отказ, СтандартнаяОбработка"},
    {u"Form", u"OnLoadDataFromSettingsAtServer", u"НаСервере", u"Настройки"},
    {u"Form", u"OnLoadUserSettingsAtServer", u"НаСервере", u"Настройки"},
    {u"Form", u"OnLoadVariantAtServer", u"НаСервере", u"Настройки"},
    {u"Form", u"OnMainServerAvailabilityChange", u"НаКлиенте", u"СтандартнаяОбработка"},
    {u"Form", u"OnOpen", u"НаКлиенте", u"Отказ"},
    {u"Form", u"OnReadAtServer", u"НаСервере", u"ТекущийОбъект"},
    {u"Form", u"OnReopen", u"НаКлиенте", u""},
    {u"Form", u"OnSaveDataInSettingsAtServer", u"НаСервере", u"Настройки"},
    {u"Form", u"OnSaveUserSettingsAtServer", u"НаСервере", u"Настройки"},
    {u"Form", u"OnSaveVariantAtServer", u"НаСервере", u"НастройкиКД"},
    {u"Form", u"OnUpdateUserSettingSetAtServer", u"НаСервере", u"СтандартнаяОбработка"},
    {u"Form", u"OnWriteAtServer", u"НаСервере", u"Отказ, ТекущийОбъект, ПараметрыЗаписи"},
    {u"Form", u"URLGetProcessing", u"НаКлиенте", u"Ключ, Представление, НавигационнаяСсылка, СтандартнаяОбработка"},
    {u"Form", u"URLListGetProcessing", u"НаКлиенте", u"СписокНавигационныхСсылок, КлючПоУмолчанию"},
    {u"Form", u"URLProcessing", u"НаКлиенте", u"НавигационнаяСсылкаФорматированнойСтроки, СтандартнаяОбработка"},
    {u"FormattedDocumentField", u"OnChange", u"НаКлиенте", u"Элемент"},
    {u"GraphicalSchemaField", u"OnActivate", u"НаКлиенте", u"Элемент"},
    {u"GraphicalSchemaField", u"Selection", u"НаКлиенте", u"Элемент"},
    {u"HTMLDocumentField", u"DocumentComplete", u"НаКлиенте", u"Элемент"},
    {u"HTMLDocumentField", u"OnClick", u"НаКлиенте", u"Элемент, ДанныеСобытия, СтандартнаяОбработка"},
    {u"InputField", u"AutoComplete", u"НаКлиенте", u"Элемент, Текст, ДанныеВыбора, ПараметрыПолученияДанных, Ожидание, СтандартнаяОбработка"},
    {u"InputField", u"ChoiceProcessing", u"НаКлиенте", u"Элемент, ВыбранноеЗначение, СтандартнаяОбработка"},
    {u"InputField", u"Clearing", u"НаКлиенте", u"Элемент, СтандартнаяОбработка"},
    {u"InputField", u"Creating", u"НаКлиенте", u"Элемент, СтандартнаяОбработка"},
    {u"InputField", u"EditTextChange", u"НаКлиенте", u"Элемент, Текст, СтандартнаяОбработка"},
    {u"InputField", u"MultipleValueOpening", u"НаКлиенте", u"Элемент, Идентификатор, СтандартнаяОбработка"},
    {u"InputField", u"OnChange", u"НаКлиенте", u"Элемент"},
    {u"InputField", u"Opening", u"НаКлиенте", u"Элемент, СтандартнаяОбработка"},
    {u"InputField", u"StartChoice", u"НаКлиенте", u"Элемент, ДанныеВыбора, СтандартнаяОбработка"},
    {u"InputField", u"StartListChoice", u"НаКлиенте", u"Элемент, СтандартнаяОбработка"},
    {u"InputField", u"TextEditEnd", u"НаКлиенте", u"Элемент, Текст, ДанныеВыбора, ПараметрыПолученияДанных, СтандартнаяОбработка"},
    {u"InputField", u"Tuning", u"НаКлиенте", u"Элемент, Направление, СтандартнаяОбработка"},
    {u"LabelDecoration", u"Click", u"НаКлиенте", u"Элемент"},
    {u"LabelDecoration", u"URLProcessing", u"НаКлиенте", u"Элемент, НавигационнаяСсылкаФорматированнойСтроки, СтандартнаяОбработка"},
    {u"LabelField", u"Click", u"НаКлиенте", u"Элемент, СтандартнаяОбработка"},
    {u"LabelField", u"OnChange", u"НаКлиенте", u"Элемент"},
    {u"LabelField", u"URLProcessing", u"НаКлиенте", u"Элемент, НавигационнаяСсылкаФорматированнойСтроки, СтандартнаяОбработка"},
    {u"Pages", u"OnCurrentPageChange", u"НаКлиенте", u"Элемент, ТекущаяСтраница"},
    {u"PictureDecoration", u"Click", u"НаКлиенте", u"Элемент"},
    {u"PictureDecoration", u"Drag", u"НаКлиенте", u"Элемент, ПараметрыПеретаскивания, СтандартнаяОбработка"},
    {u"PictureDecoration", u"DragCheck", u"НаКлиенте", u"Элемент, ПараметрыПеретаскивания, СтандартнаяОбработка"},
    {u"PictureField", u"Click", u"НаКлиенте", u"Элемент, СтандартнаяОбработка"},
    {u"RadioButtonField", u"OnChange", u"НаКлиенте", u"Элемент"},
    {u"SpreadSheetDocumentField", u"AdditionalDetailProcessing", u"НаКлиенте", u"Элемент, Расшифровка, СтандартнаяОбработка"},
    {u"SpreadSheetDocumentField", u"BeforePrint", u"НаКлиенте", u"Элемент, ДиалогПечати, Отказ"},
    {u"SpreadSheetDocumentField", u"BeforeWrite", u"НаКлиенте", u"Элемент, Копирование, Отказ"},
    {u"SpreadSheetDocumentField", u"DetailProcessing", u"НаКлиенте", u"Элемент, Расшифровка, СтандартнаяОбработка, ДополнительныеПараметры"},
    {u"SpreadSheetDocumentField", u"Drag", u"НаКлиенте", u"Элемент, ПараметрыПеретаскивания, СтандартнаяОбработка, Область"},
    {u"SpreadSheetDocumentField", u"DragCheck", u"НаКлиенте", u"Элемент, ПараметрыПеретаскивания, СтандартнаяОбработка, Область"},
    {u"SpreadSheetDocumentField", u"OnActivate", u"НаКлиенте", u"Элемент"},
    {u"SpreadSheetDocumentField", u"OnChange", u"НаКлиенте", u"Элемент"},
    {u"SpreadSheetDocumentField", u"OnChangeAreaContent", u"НаКлиенте", u"Элемент, Область"},
    {u"SpreadSheetDocumentField", u"Selection", u"НаКлиенте", u"Элемент, Область, СтандартнаяОбработка"},
    {u"SpreadSheetDocumentField", u"URLProcessing", u"НаКлиенте", u"Элемент, НавигационнаяСсылкаФорматированнойСтроки, СтандартнаяОбработка"},
    {u"Table", u"AfterDeleteRow", u"НаКлиенте", u"Элемент"},
    {u"Table", u"BeforeAddRow", u"НаКлиенте", u"Элемент, Отказ, Копирование, Родитель, Группа, Параметр"},
    {u"Table", u"BeforeCollapse", u"НаКлиенте", u"Элемент, Строка, Отказ"},
    {u"Table", u"BeforeDeleteRow", u"НаКлиенте", u"Элемент, Отказ"},
    {u"Table", u"BeforeEditEnd", u"НаКлиенте", u"Элемент, НоваяСтрока, ОтменаРедактирования, Отказ"},
    {u"Table", u"BeforeExpand", u"НаКлиенте", u"Элемент, Строка, Отказ"},
    {u"Table", u"BeforeLoadUserSettingsAtServer", u"НаСервере", u"Элемент, Настройки"},
    {u"Table", u"BeforeRowChange", u"НаКлиенте", u"Элемент, Отказ"},
    {u"Table", u"ChoiceProcessing", u"НаКлиенте", u"Элемент, ВыбранноеЗначение, СтандартнаяОбработка"},
    {u"Table", u"Drag", u"НаКлиенте", u"Элемент, ПараметрыПеретаскивания, СтандартнаяОбработка, Строка, Поле"},
    {u"Table", u"DragCheck", u"НаКлиенте", u"Элемент, ПараметрыПеретаскивания, СтандартнаяОбработка, Строка, Поле"},
    {u"Table", u"DragEnd", u"НаКлиенте", u"Элемент, ПараметрыПеретаскивания, СтандартнаяОбработка"},
    {u"Table", u"DragStart", u"НаКлиенте", u"Элемент, ПараметрыПеретаскивания, Выполнение"},
    {u"Table", u"NewWriteProcessing", u"НаКлиенте", u"НовыйОбъект, Источник, СтандартнаяОбработка"},
    {u"Table", u"OnActivateCell", u"НаКлиенте", u"Элемент"},
    {u"Table", u"OnActivateField", u"НаКлиенте", u"Элемент"},
    {u"Table", u"OnActivateRow", u"НаКлиенте", u"Элемент"},
    {u"Table", u"OnChange", u"НаКлиенте", u"Элемент"},
    {u"Table", u"OnCurrentParentChange", u"НаКлиенте", u"Элемент"},
    {u"Table", u"OnEditEnd", u"НаКлиенте", u"Элемент, НоваяСтрока, ОтменаРедактирования"},
    {u"Table", u"OnGetDataAtServer", u"НаСервереБезКонтекста", u"ИмяЭлемента, Настройки, Строки"},
    {u"Table", u"OnLoadUserSettingsAtServer", u"НаСервере", u"Элемент, Настройки"},
    {u"Table", u"OnStartEdit", u"НаКлиенте", u"Элемент, НоваяСтрока, Копирование"},
    {u"Table", u"OnUpdateUserSettingSetAtServer", u"НаСервере", u"Элемент, СтандартнаяОбработка"},
    {u"Table", u"RefreshRequestProcessing", u"НаКлиенте", u"Элемент"},
    {u"Table", u"Selection", u"НаКлиенте", u"Элемент, ВыбраннаяСтрока, Поле, СтандартнаяОбработка"},
    {u"Table", u"ValueChoice", u"НаКлиенте", u"Элемент, Значение, СтандартнаяОбработка"},
    {u"TextDocumentField", u"OnChange", u"НаКлиенте", u"Элемент"},
    {u"TrackBarField", u"OnChange", u"НаКлиенте", u"Элемент"},
};

constexpr char16_t kCr = u'\r';
constexpr char16_t kLf = u'\n';
constexpr std::u16string_view kCrLf = u"\r\n";

/// Символ, который может быть частью имени процедуры или переменной.
bool isIdentChar(char16_t ch) {
    return (ch >= u'0' && ch <= u'9') || (ch >= u'a' && ch <= u'z') ||
           (ch >= u'A' && ch <= u'Z') || (ch >= u'а' && ch <= u'я') ||
           (ch >= u'А' && ch <= u'Я') || ch == u'_' || ch == u'ё' || ch == u'Ё';
}

bool isBlankChar(char16_t ch) {
    return ch == u' ' || ch == u'\t';
}

bool endsWithCrLf(std::u16string_view text) {
    return text.size() >= 2 && text[text.size() - 2] == kCr &&
           text[text.size() - 1] == kLf;
}

} // namespace

std::u16string formEventName(std::u16string_view guid) {
    const std::u16string normalized = cf::normalizeGuidText(guid);
    for (const EventRow& row : kEventRows) {
        if (row.guid == normalized) {
            return row.event;
        }
    }
    return std::u16string();
}

std::vector<std::u16string> formEventNamesForTag(std::u16string_view tag) {
    std::vector<std::u16string> names;
    for (const EventRow& row : kEventRows) {
        if (std::u16string_view(row.tag) != tag) {
            continue;
        }
        // У `BeforeWrite`/`BeforeWriteAtServer` в таблице два GUID-а — вариант
        // формы документа и вариант остальных форм; имя события одно.
        bool known = false;
        for (const std::u16string& existing : names) {
            if (existing == std::u16string_view(row.event)) {
                known = true;
                break;
            }
        }
        if (!known) {
            names.emplace_back(row.event);
        }
    }
    return names;
}

std::u16string formEventGuid(std::u16string_view tag, std::u16string_view name,
                             bool documentForm) {
    constexpr std::u16string_view kDocumentBeforeWrite =
        u"8a5894c9-d2ff-4c1d-b433-89cc352bbfbc";
    constexpr std::u16string_view kDocumentBeforeWriteAtServer =
        u"8f42e083-be92-4102-b1f0-fa58452c1a63";
    constexpr std::u16string_view kOtherBeforeWrite =
        u"9cc34712-da5f-4faa-a653-343d2085fbe8";
    constexpr std::u16string_view kOtherBeforeWriteAtServer =
        u"bf0ac0e1-bcbb-4dfe-8fc4-0b1923b461a6";
    std::u16string fallback;
    for (const EventRow& row : kEventRows) {
        if (std::u16string_view(row.tag) != tag || std::u16string_view(row.event) != name) {
            continue;
        }
        // События записи объекта у форм документов: `BeforeWrite` —
        // 8a5894c9…, `BeforeWriteAtServer` — 8f42e083…; у остальных форм
        // 9cc34712… и bf0ac0e1… (замер ADR-0191).
        const std::u16string_view guid = row.guid;
        const bool documentVariant = guid == kDocumentBeforeWrite ||
                                     guid == kDocumentBeforeWriteAtServer;
        const bool otherVariant = guid == kOtherBeforeWrite ||
                                  guid == kOtherBeforeWriteAtServer;
        if (documentVariant || otherVariant) {
            if (documentVariant == documentForm) {
                return row.guid;
            }
            if (fallback.empty()) {
                fallback = row.guid;
            }
            continue;
        }
        return row.guid;
    }
    return fallback;
}

bool isFormEventRecord(const cf::TextNode& node) {
    return strictEventRecord(node);
}

void appendFormEventRecord(const cf::TextNode& record,
                           std::vector<FormEventBinding>* out) {
    if (out == nullptr || record.children.empty()) {
        return;
    }
    const std::int64_t events = record.children[0].toInteger();
    if (events < 1) {
        return;
    }
    const std::size_t n = static_cast<std::size_t>(events);
    for (std::size_t i = 0; i < n; ++i) {
        if (2 + 2 * i >= record.children.size()) {
            return;
        }
        const std::u16string guid = record.children[1 + 2 * i].normalizedGuid();
        FormEventBinding binding;
        binding.name = formEventName(guid);
        if (binding.name.empty()) {
            binding.name = u"Event." + guid;
        }
        binding.handler = record.children[2 + 2 * i].value;
        out->push_back(std::move(binding));
    }
}

void readFormEvents(const cf::TextNode& node, std::vector<FormEventBinding>* out) {
    if (out == nullptr) {
        return;
    }
    collectEvents(node, 0, out);
}

std::vector<FormEventSlot> formEventSlots(const cf::TextNode& item) {
    std::vector<FormEventSlot> slots;
    // Сначала записи прямых полей узла: у поля ввода это `OnChange` (поле 40).
    for (std::size_t i = 0; i < item.children.size(); ++i) {
        const cf::TextNode& child = item.children[i];
        if (child.isList() && strictEventRecord(child)) {
            slots.push_back(FormEventSlot{FormEventSlot::npos, i});
        }
    }
    // Затем записи узла расположения — на один уровень вглубь и без захода в
    // вложенные элементы: у контекстного меню и расширенной подсказки свои
    // наборы того же вида (то же правило, что у чтения).
    for (std::size_t i = 0; i < item.children.size(); ++i) {
        const cf::TextNode& child = item.children[i];
        if (!child.isList() || strictEventRecord(child) || isElementNode(child)) {
            continue;
        }
        for (std::size_t j = 0; j < child.children.size(); ++j) {
            const cf::TextNode& nested = child.children[j];
            if (!nested.isList() || !strictEventRecord(nested) || isElementNode(nested)) {
                continue;
            }
            slots.push_back(FormEventSlot{i, j});
        }
    }
    return slots;
}

std::vector<FormEventBinding> applyFormEventEdit(
    const std::vector<FormEventBinding>& current, const FormEventEdit& edit) {
    std::vector<FormEventBinding> result;
    if (!edit.clear) {
        for (const FormEventBinding& binding : current) {
            bool removed = false;
            for (const std::u16string& name : edit.remove) {
                if (name == binding.name) {
                    removed = true;
                    break;
                }
            }
            if (!removed) {
                result.push_back(binding);
            }
        }
    }
    // `set` заменяет обработчик с тем же именем события на месте, а новое
    // событие дописывается в конец — порядок платформы сохраняется.
    for (const FormEventBinding& binding : edit.set) {
        bool replaced = false;
        for (FormEventBinding& existing : result) {
            if (existing.name == binding.name) {
                existing.handler = binding.handler;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            result.push_back(binding);
        }
    }
    return result;
}

cf::TextNode makeFormEventRecord(const std::vector<FormEventBinding>& events,
                                 std::u16string_view tag, bool documentForm,
                                 int* skipped) {
    if (skipped != nullptr) {
        *skipped = 0;
    }
    std::vector<std::u16string> guids;
    std::vector<std::u16string> handlers;
    for (const FormEventBinding& binding : events) {
        if (binding.name.empty() || binding.handler.empty()) {
            continue;
        }
        const std::u16string guid = formEventGuid(tag, binding.name, documentForm);
        if (guid.empty()) {
            if (skipped != nullptr) {
                ++*skipped;
            }
            continue;
        }
        guids.push_back(guid);
        handlers.push_back(binding.handler);
    }
    cf::TextNode record;
    record.kind = cf::TextNode::Kind::List;
    record.children.push_back(integerNode(static_cast<std::int64_t>(guids.size())));
    for (std::size_t i = 0; i < guids.size(); ++i) {
        record.children.push_back(guidNode(guids[i]));
        record.children.push_back(textNode(handlers[i]));
    }
    record.children.push_back(integerNode(1));
    record.children.push_back(integerNode(0));
    for (const std::u16string& guid : guids) {
        record.children.push_back(guidNode(guid));
        record.children.push_back(integerNode(0));
        record.children.push_back(integerNode(1));
    }
    return record;
}

FormHandlerSignature formHandlerSignature(std::u16string_view tag,
                                         std::u16string_view event) {
    for (const HandlerRow& row : kHandlerRows) {
        if (std::u16string_view(row.tag) == tag && std::u16string_view(row.event) == event) {
            FormHandlerSignature signature;
            signature.directive = row.directive;
            signature.parameters = row.parameters;
            signature.known = true;
            return signature;
        }
    }
    return FormHandlerSignature{};
}

std::u16string formHandlerStub(std::u16string_view tag, std::u16string_view event,
                               std::u16string_view handler) {
    const FormHandlerSignature signature = formHandlerSignature(tag, event);
    std::u16string stub;
    if (!signature.directive.empty()) {
        stub += u'&';
        stub += signature.directive;
        stub += kCrLf;
    }
    stub += u"Процедура ";
    stub += handler;
    stub += u'(';
    stub += signature.parameters;
    stub += u')';
    stub += kCrLf;
    // Тело незаполненного обработчика — строка из одного табулятора: так
    // выглядят процедуры без кода в корпусе (замер ADR-0193).
    stub += u'\t';
    stub += kCrLf;
    stub += u"КонецПроцедуры";
    return stub;
}

bool formModuleHasHandler(std::u16string_view module, std::u16string_view handler) {
    if (handler.empty()) {
        return false;
    }
    // BSL не различает регистр: `Процедура приизменении` — та же процедура.
    const std::u16string folded = v8::base::foldCase(module);
    const std::u16string wanted = v8::base::foldCase(handler);
    const std::u16string_view view(folded);
    for (const std::u16string_view keyword : {std::u16string_view(u"процедура"),
                                              std::u16string_view(u"функция")}) {
        std::size_t search = 0;
        while (true) {
            const std::size_t position = view.find(keyword, search);
            if (position == std::u16string_view::npos) {
                break;
            }
            search = position + keyword.size();
            // Ключевое слово стоит в начале строки (после директивы или без неё):
            // упоминание в комментарии или строковом литерале — не объявление.
            bool lineStart = true;
            for (std::size_t back = position; back > 0; --back) {
                const char16_t ch = view[back - 1];
                if (ch == kLf) {
                    break;
                }
                if (!isBlankChar(ch)) {
                    lineStart = false;
                    break;
                }
            }
            if (!lineStart) {
                continue;
            }
            std::size_t cursor = position + keyword.size();
            while (cursor < view.size() && isBlankChar(view[cursor])) {
                ++cursor;
            }
            if (cursor + wanted.size() > view.size()) {
                continue;
            }
            if (view.substr(cursor, wanted.size()) != std::u16string_view(wanted)) {
                continue;
            }
            std::size_t after = cursor + wanted.size();
            while (after < view.size() && isBlankChar(view[after])) {
                ++after;
            }
            if (after < view.size() && view[after] == u'(') {
                return true;
            }
        }
    }
    return false;
}

bool ensureFormHandlers(std::u16string& module, std::u16string_view tag,
                        const std::vector<FormEventBinding>& events,
                        std::vector<std::u16string>* created, std::u16string* error) {
    std::u16string text = module;
    for (const FormEventBinding& binding : events) {
        if (binding.name.empty() || binding.handler.empty()) {
            continue;
        }
        if (formModuleHasHandler(text, binding.handler)) {
            continue;
        }
        if (!formHandlerSignature(tag, binding.name).known) {
            if (error != nullptr) {
                *error = u"Обработчик «" + binding.handler + u"»: сочетание вида «" +
                         std::u16string(tag) + u"» и события «" + binding.name +
                         u"» не измерено — заготовку процедуры создать нельзя";
            }
            return false;
        }
        const std::u16string stub = formHandlerStub(tag, binding.name, binding.handler);
        if (text.empty()) {
            text = stub;
        } else {
            // Между процедурами платформы ровно одна пустая строка (замер ADR-0193).
            if (!endsWithCrLf(text)) {
                text += kCrLf;
            }
            text += kCrLf;
            text += stub;
        }
        text += kCrLf;
        if (created != nullptr) {
            created->push_back(binding.handler);
        }
    }
    module = std::move(text);
    return true;
}

std::u16string normalizeFormModule(std::u16string_view text) {
    std::u16string out;
    out.reserve(text.size() + 2);
    if (!text.empty() && text.front() == u'\xFEFF') {
        text.remove_prefix(1);
    }
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char16_t ch = text[i];
        if (ch == kCr && i + 1 < text.size() && text[i + 1] == kLf) {
            out += kCrLf;
            ++i;
            continue;
        }
        if (ch == kLf) {
            out += kCrLf;
            continue;
        }
        out.push_back(ch);
    }
    return out;
}

} // namespace v8::metadata
