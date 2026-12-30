#include "form_view.h"

#include "v8/form/form_styles.h"
#include "v8/form/form_types.h"
#include "v8/form/form_xml_writer.h"
#include "v8/metadata/form_events.h"

#include "form_field_dialog.h"
#include "form_group_dialog.h"
#include "form_button_dialog.h"
#include "form_decoration_dialog.h"
#include "form_pages_dialog.h"
#include "object_inspector.h"

#include <algorithm>
#include <cmath>
#include <functional>

#include <QAbstractItemView>
#include <QAction>
#include <QBoxLayout>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFormLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QScrollBar>
#include <QSpinBox>
#include <QDateEdit>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QMessageBox>
#include <QFontDatabase>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSplitter>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTabWidget>
#include <QTextDocument>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <filesystem>

#include "bsl_editor.h"
#include "v8/base/string_utils.h"
#include "formui/form_buttons.h"
#include "formui/form_containers.h"
#include "formui/form_fields.h"
#include "formui/form_layout.h"
#include "formui/form_menu.h"
#include "formui/form_style.h"
#include "formui/form_table.h"
#include "shell/chrome.h"
#include "shell/theme.h"

namespace {

QString toQString(const std::u16string& text) {
    return QString::fromStdU16String(text);
}

/// Текст типа реквизита для таблицы.  У двоичной формы нет человекочитаемой
/// строки типа: показываем вид (`Строка`, `Число`, …) и GUID ссылочного типа.
QString attributeTypeText(const v8::form::Attribute& attribute) {
    QString typeText = toQString(attribute.typeHint);
    if (!typeText.isEmpty()) {
        return typeText;
    }
    if (!attribute.typeGuid.empty()) {
        return QStringLiteral("Ссылка (") + toQString(attribute.typeGuid) +
               QStringLiteral(")");
    }
    switch (attribute.kind) {
    case v8::form::ValueKind::String:
        return QStringLiteral("Строка");
    case v8::form::ValueKind::UnlimitedString:
        return QStringLiteral("Строка неограниченной длины");
    case v8::form::ValueKind::Date:
        return QStringLiteral("Дата");
    case v8::form::ValueKind::Boolean:
        return QStringLiteral("Булево");
    case v8::form::ValueKind::Number:
        return QStringLiteral("Число");
    case v8::form::ValueKind::Reference:
        return QStringLiteral("Ссылка");
    case v8::form::ValueKind::Enum:
        return QStringLiteral("Перечисление");
    case v8::form::ValueKind::Unknown:
        return {};
    }
    return {};
}

/// Пути данных, по которым видно, что реквизит или его колонка выведены на
/// форму.  Это тот же признак, по которому Nexo BSL рисует точку в колонке
/// «На форме»: путь элемента совпадает с именем реквизита (для колонки —
/// `Имя.Колонка`).  Собираем и вложенные элементы: группа — такой же
/// элемент формы, как поле.
void collectAttributeDataPaths(const std::vector<v8::form::Item>& items,
                               std::set<QString>* paths) {
    for (const v8::form::Item& item : items) {
        if (!item.dataPath.empty()) {
            paths->insert(toQString(item.dataPath));
        }
        collectAttributeDataPaths(item.children, paths);
    }
}

/// Подпись элемента: собственный заголовок из формы, иначе имя.  В форме
/// заголовок часто не заполнен, но имя у элемента есть всегда.
QString itemLabel(const v8::form::Item& item) {
    if (!item.title.empty()) {
        return toQString(item.title);
    }
    if (!item.name.empty()) {
        return toQString(item.name);
    }
    return QStringLiteral("(без имени)");
}

/// Группа или страница, которую принимает перенос поля.  Список строится по
/// всему дереву с отступами по вложенности: цель можно выбрать и внутри
/// соседней группы страниц, а не только на верхнем уровне формы.
QString fieldGroupLabel(const v8::form::Item& item, int depth) {
    const QString name = toQString(item.name);
    const QString title = toQString(item.title);
    QString label = title.isEmpty() || title == name
                        ? name
                        : title + QStringLiteral(" — ") + name;
    label += item.groupKind == 4 ? QStringLiteral(" · страница") : QStringLiteral(" · группа");
    if (depth > 0) {
        label.prepend(QString(depth * 2, QLatin1Char(' ')));
    }
    return label;
}

void collectFieldGroupTargets(const std::vector<v8::form::Item>& items,
                              const v8::form::Item* currentGroup, int depth,
                              QStringList* labels,
                              std::vector<const v8::form::Item*>* targets) {
    for (const v8::form::Item& item : items) {
        if (item.type == v8::form::ItemType::Group &&
            (item.groupKind == 4 || item.groupKind == 5) && !item.name.empty() &&
            &item != currentGroup) {
            labels->append(fieldGroupLabel(item, depth));
            targets->push_back(&item);
        }
        collectFieldGroupTargets(item.children, currentGroup, depth + 1, labels, targets);
    }
}

/// Подпись поля: Title из формы, затем синоним реквизита формы по DataPath,
/// затем известные стандартные реквизиты объекта, затем имя.
/// Иконка кнопки по подписи, картинке и имени команды: 1С рисует
/// командные кнопки пиктограммами, а текст оставляет во всплывающей подсказке.
v8::formui::Glyph buttonGlyph(const v8::form::Item& item) {
    const QString key = (toQString(item.title) + QLatin1Char(' ') +
                         toQString(item.picture) + QLatin1Char(' ') +
                         toQString(item.commandName))
                            .toLower();
    const auto has = [&key](const char* text) {
        return key.contains(QString::fromUtf8(text));
    };
    if (has("на основан") || has("createbasedon")) {
        return v8::formui::Glyph::CreateBasedOn;
    }
    // `StdPicture.CreateListItem` — зелёный плюс «Создать», а не список:
    // подстрока «list» в имени картинки сбивала вид кнопки, и панель таблицы
    // рисовала значок списка (ADR-0148).
    if (has("createlistitem")) {
        return v8::formui::Glyph::Create;
    }
    if (has("запис") || has("save")) {
        return v8::formui::Glyph::Save;
    }
    if (has("провести") || has("провед") || has("post")) {
        return v8::formui::Glyph::Post;
    }
    if (has("открыть") || has("opengo") || has("open")) {
        return v8::formui::Glyph::Open;
    }
    if (has("печат") || has("print")) {
        return v8::formui::Glyph::Print;
    }
    if (has("удал") || has("delete")) {
        return v8::formui::Glyph::Delete;
    }
    if (has("измен") || has("change") || has("pencil")) {
        return v8::formui::Glyph::Pencil;
    }
    if (has("просмотр") || has("view") || has("поиск") || has("search")) {
        return v8::formui::Glyph::Search;
    }
    if (has("обнов") || has("refresh")) {
        return v8::formui::Glyph::Refresh;
    }
    if (has("справ") || has("help")) {
        return v8::formui::Glyph::Help;
    }
    if (has("вниман") || has("warning")) {
        return v8::formui::Glyph::Warning;
    }
    if (has("список") || has("list") || has("отчёт") || has("отчет")) {
        return v8::formui::Glyph::List;
    }
    // «Переместить вверх» и «Переместить вниз» отличаются только последним
    // словом, а «перемест» есть в обоих: направление проверяется первым,
    // иначе обе кнопки получали стрелку вверх.
    if (has("вниз") || has("movedown") || has("down")) {
        return v8::formui::Glyph::Down;
    }
    if (has("вверх") || has("moveup") || has("перемест") || has("up")) {
        return v8::formui::Glyph::Up;
    }
    if (has("добав") || has("создат") || has("заполн") || has("add") ||
        has("create") || has("fill")) {
        return v8::formui::Glyph::Create;
    }
    return v8::formui::Glyph::More;
}

/// Группы заполнения («Заполнение», «Заполнить в строках») платформа в меню
/// «Еще» не выводит, пока ни одна их команда недоступна: у новой формы
/// документа и пустой таблицы авансового отчёта их в меню нет, а у документа с
/// заполненной строкой «Заполнить в строках» появляется (ADR-0213).  У превью
/// данных нет, поэтому такие группы опускаются всегда.
bool isFillGroup(const v8::form::Item& item) {
    if (!item.popup) {
        return false;
    }
    constexpr std::u16string_view prefix = u"Заполн";
    return item.title.size() >= prefix.size() &&
           item.title.compare(0, prefix.size(), prefix) == 0;
}

/// Шрифт элемента из `<Font>` формы.  У ссылки на элемент стиля семейство,
/// размер и начертания раскрыты `resolveStyleFonts` по выгрузке («Заголовки
/// строк шрифт» — курсив на основе `NormalTextFont`), у собственного шрифта они
/// стоят в самой форме.  Без `<Font>` элемент рисуется шрифтом темы.
QFont itemFont(const v8::form::Item& item) {
    QFont font = v8::formui::style::font();
    if (!item.font.defined) {
        return font;
    }
    if (!item.font.faceName.empty()) {
        font.setFamily(toQString(item.font.faceName));
    }
    if (item.font.heightTenths > 0) {
        // `FontSpec` хранит кегль в десятых пункта (12 pt — 120): двоичная
        // запись пишет его так же, а `<Font height="…">` выгрузки — в пунктах
        // и переводится при разборе (ADR-0232).
        font.setPointSizeF(static_cast<qreal>(item.font.heightTenths) / 10.0);
    }
    if (item.font.hasFlags) {
        font.setBold(item.font.bold);
        font.setItalic(item.font.italic);
        font.setUnderline(item.font.underline);
        font.setStrikeOut(item.font.strikeout);
    }
    return font;
}

QString humanizeName(const std::u16string& name) {
    QString text = toQString(name);
    QString result;
    for (int i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        if (i > 0 && ch.isUpper() && !text.at(i - 1).isUpper()) {
            result += QLatin1Char(' ');
        }
        result += i == 0 ? ch : ch.toLower();
    }
    return result;
}

/// Цвет панели итогов и служебных значений из `<BackColor>`/`<TextColor>`
/// формы.  1С хранит ссылку на элемент стиля (`style:ИтогиФон`), а не цвет:
/// просмотрщик берёт соответствующий цвет своей гаммы.  Двоичная форма пишет
/// ещё и абсолютный цвет (`#RRGGBB`) или web-цвет (`web:Gainsboro`).
QColor styleTokenColor(const std::u16string& token) {
    if (token.empty()) {
        return {};
    }
    if (token.compare(0, 5, u"style") == 0) {
        if (token == u"style:ИтогиФон" || token == u"style:ИтогиФонГруппы") {
            return v8::formui::style::kHover;
        }
        if (token == u"style:SpecialTextColor") {
            return v8::formui::style::kDanger;
        }
        if (token == u"style:ГиперссылкаЦвет") {
            return v8::formui::style::kLink;
        }
        return {};
    }
    if (token.front() == u'#') {
        const QColor color(toQString(token));
        return color.isValid() ? color : QColor();
    }
    if (token.compare(0, 4, u"web:") == 0) {
        // Имена web-цветов 1С — стандартные имена SVG, их понимает QColor.
        const QColor color(
            toQString(std::u16string(token.begin() + 4, token.end())));
        return color.isValid() ? color : QColor();
    }
    return {};
}

QString fieldCaption(const v8::form::Form& form, const v8::form::Item& item) {
    if (!item.title.empty()) {
        return toQString(item.title);
    }
    std::u16string key = item.dataPath;
    const std::size_t dot = key.find_last_of(u'.');
    if (dot != std::u16string::npos) {
        key = key.substr(dot + 1);
    }
    for (const v8::form::Attribute& attribute : form.attributes) {
        if (v8::base::equalsIgnoreCase(attribute.name, key)) {
            if (!attribute.synonym.empty()) {
                return toQString(attribute.synonym);
            }
            return toQString(attribute.name);
        }
    }
    // Синоним реквизита объекта метаданных: в форме хранятся только заголовки,
    // а «Отклонено», «Получен аванс» и «Цена включает НДС» живут в описании
    // документа (applyObjectInfo).
    if (!item.synonym.empty()) {
        return toQString(item.synonym);
    }
    if (key == u"Description") {
        return QStringLiteral("Наименование");
    }
    if (key == u"Code") {
        return QStringLiteral("Код");
    }
    // Стандартные реквизиты объекта платформа хранит английскими именами;
    // в форме 1С показывает их синонимы, а не «Number».
    if (key == u"Number") {
        return QStringLiteral("Номер");
    }
    if (key == u"Date") {
        return QStringLiteral("Дата");
    }
    if (key == u"Posted") {
        return QStringLiteral("Проведён");
    }
    if (key == u"DeletionMark") {
        return QStringLiteral("Пометка удаления");
    }
    if (key == u"LineNumber") {
        return QStringLiteral("N");
    }
    if (key == u"Ref") {
        return QStringLiteral("Ссылка");
    }
    return key.empty() ? QStringLiteral("Поле") : humanizeName(key);
}

/// Кнопка «перейти» справа от ссылочного поля: 24 px и 2 px зазора.  Ширина
/// поля 1С считается вместе с ней: «Организация» занимает 259 px, а в ужатом
/// виде 161 px вместе с кнопкой (снимок 8.3.27, ADR-0154).
constexpr int kOpenButtonWidth = 24;
constexpr int kOpenButtonGap = 2;

/// Зазор между полями ряда: у клиента «Номер» кончается на 434, подпись «от:»
/// начинается через 5 px (232 + 202 = 434), а поля шапки стоят через 4 px.
constexpr int kFieldRowGap = 4;

/// Кнопка «перейти» справа от ссылочного поля.  В XML она включается
/// `<OpenButton>`, а при отсутствии тега платформа показывает её для ссылок:
/// у «Организации» и «Подразделения» кнопка есть, у «Валюты» выключена явно,
/// у списка выбора (`ListChoiceMode`) её нет.
bool wantsOpenButton(const v8::form::Item& item, v8::form::ValueKind kind) {
    if (item.fieldKind != v8::form::FieldKind::Input &&
        item.fieldKind != v8::form::FieldKind::Unknown) {
        return false;
    }
    if (item.listChoiceMode) {
        return false;
    }
    if (item.openButton >= 0) {
        return item.openButton == 1;
    }
    return kind == v8::form::ValueKind::Reference;
}

QString itemKindLabel(const v8::form::Item& item) {
    return toQString(v8::form::itemKindTitle(item));
}

/// Положение группы в родителе словами платформенной выгрузки — для правки
/// XML-формы (ADR-0185): 0 — Left/Top, 1 — Center, 2 — Right/Bottom.
QString groupAlignText(int code, bool vertical) {
    switch (code) {
    case 0:
        return vertical ? QStringLiteral("Top") : QStringLiteral("Left");
    case 1:
        return QStringLiteral("Center");
    case 2:
        return vertical ? QStringLiteral("Bottom") : QStringLiteral("Right");
    default:
        return {};
    }
}

/// Служебные записи двоичной формы — «РасширеннаяПодсказка» и
/// «КонтекстноеМеню» — лежат в дереве детьми группы, а в XML-выгрузке их там
/// нет: правило «занимает ли элемент место» живёт в раскладке (ADR-0214).
bool isLayoutChild(const v8::form::Item& item) {
    return v8::formui::layout::isLayoutItem(item);
}

bool isCommandBar(const v8::form::Item& item) {    if (item.type == v8::form::ItemType::AutoCommandBar) {
        return true;
    }
    if (item.type != v8::form::ItemType::Group) {
        return false;
    }
    if (item.groupKind == 9 || item.groupKind == 6) {
        return true;
    }
    // Обычная горизонтальная группа из одних кнопок — та же командная
    // панель (в XML такие группы встречаются без Group=CommandBar).  Служебные
    // записи двоичной формы (расширенная подсказка группы, контекстное меню)
    // лежат её детьми, а выгрузка их в дерево не пишет: без пропуска группа
    // «ГруппаКоманды» формы списка «БонусныеПрограммыЛояльности» из базы
    // оставалась обычной группой, и кнопка рисовалась подписью 418 px вместо
    // пиктограммы 30 px в панели (ADR-0234).  Режим «горизонтально, если
    // помещается» (2) сюда не входит: в записи у него стоит та же единица
    // ориентации, а выгрузка тега не пишет вовсе, поэтому группа «ГруппаЗакрыть»
    // из базы становилась панелью, а из выгрузки — обычной группой.
    if (item.groupKind == 5 && item.orientation == 1 && item.groupMode != 2) {
        bool anyButton = false;
        for (const v8::form::Item& child : item.children) {
            if (!child.visible || v8::form::isServiceItem(child)) {
                continue;
            }
            if (child.type != v8::form::ItemType::Button) {
                return false;
            }
            anyButton = true;
        }
        return anyButton;
    }
    return false;
}

bool isPages(const v8::form::Item& item) {
    // 3 — группа-страницы, 4 — одна страница внутри неё; вкладки строятся
    // только по группе, иначе страница превращалась бы в отдельный QTabWidget.
    return item.type == v8::form::ItemType::Group && item.groupKind == 3;
}

/// Сколько видимых элементов лежит внутри контейнера: запись группы, страницы
/// или таблицы хранит детей внутри себя, поэтому удаление контейнера уносит и
/// их, а подтверждение называет их число.  Служебные узлы (контекстное меню,
/// расширенная подсказка) — правило `v8::form::isServiceItem`, ADR-0207 — не
/// считаются, иначе у кнопки «внутри» оказывалась бы её подсказка.  Вызов идёт
/// без пространства имён: аргумент — `v8::form::Item`, и функцию находит ADL.
int descendantCount(const v8::form::Item& item) {
    int count = 0;
    for (const v8::form::Item& child : item.children) {
        if (!isServiceItem(child)) {
            ++count;
        }
        count += descendantCount(child);
    }
    return count;
}

/// Ряд формы с вертикальными пунктирами между элементами.  Клиент 8.3.27
/// рисует линию штрихами 4/2 px в зазоре между соседними растягиваемыми
/// элементами (x = 615 при листе 224…960, то есть 4 px после правого края
/// левой колонки) цветом #DCDCDC, а не цветом рамки поля.  В `Form.xml`
/// такого элемента нет — разделители строит раскладка по правилам справки
/// ИТС, их может быть несколько в одном ряду (ADR-0154, ADR-0161, ADR-0205).
class FormRow final : public QWidget {
public:
    explicit FormRow(QWidget* parent) : QWidget(parent) {}

    void setColumnSeparators(std::vector<int> positions) {
        separators_ = std::move(positions);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        if (separators_.empty()) {
            return;
        }
        QPainter painter(this);
        QPen pen(v8::formui::style::columnSeparator());
        pen.setStyle(Qt::CustomDashLine);
        pen.setDashPattern({4.0, 2.0});
        painter.setPen(pen);
        for (const int x : separators_) {
            painter.drawLine(x, 0, x, height() - 1);
        }
    }

private:
    std::vector<int> separators_;
};

/// Рамка вокруг выбранного в дереве элемента.  Отдельный прозрачный виджет
/// поверх области прокрутки: собственного «выделения» у произвольных
/// formui-контролов нет, а менять их стиль на время выбора нельзя.
class FormSelectionOverlay final : public QWidget {
public:
    explicit FormSelectionOverlay(QWidget* parent) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hide();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        QPen pen(v8::formui::style::kFocus);
        pen.setStyle(Qt::DashLine);
        pen.setWidth(2);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect().adjusted(1, 1, -2, -2));
    }
};

/// Ищет элемент прочитанной формы по имени — так сохранение узнаёт, менялся ли
/// набор обработчиков событий выбранного элемента (ADR-0195).
const v8::form::Item* findSavedItem(const std::vector<v8::form::Item>& items,
                                    std::u16string_view name) {
    for (const v8::form::Item& item : items) {
        if (v8::base::equalsIgnoreCase(item.name, name)) {
            return &item;
        }
        if (const v8::form::Item* nested = findSavedItem(item.children, name)) {
            return nested;
        }
    }
    return nullptr;
}

const v8::form::Item* findFormItem(const std::vector<v8::form::Item>& items,
                                   std::u16string_view name) {
    if (name.empty()) {
        return nullptr;
    }
    for (const v8::form::Item& item : items) {
        if (v8::base::equalsIgnoreCase(item.name, name)) {
            return &item;
        }
        if (const v8::form::Item* nested = findFormItem(item.children, name)) {
            return nested;
        }
    }
    return nullptr;
}

} // namespace

namespace {

/// Имя элемента, который тащат из дерева структуры.  Перенос адресован по
/// имени: писатели формы не принимают указатель на узел разобранной модели, а
/// после записи дерево пересобирается заново.
constexpr char kFormStructureMime[] = "application/x-v8-form-item";

QString draggedStructureItemName(const QMimeData* mime) {
    if (mime == nullptr || !mime->hasFormat(QLatin1String(kFormStructureMime))) {
        return {};
    }
    return QString::fromUtf8(mime->data(QLatin1String(kFormStructureMime)));
}

/// Дерево структуры с переносом полей.  Само дерево ничего не пишет: dropEvent
/// только сообщает FormView имя поля и цель, а FormView вызывает писатель.
/// Встроенный DragDrop QTreeWidget для этого не подходит — он переставлял бы
/// строки в памяти, не меняя Form.xml и payload.
class FormStructureTree final : public QTreeWidget {
public:
    explicit FormStructureTree(QWidget* parent = nullptr) : QTreeWidget(parent) {
        setDragEnabled(true);
        setAcceptDrops(true);
        setDropIndicatorShown(false);
        setDragDropMode(QAbstractItemView::DragDrop);
        setDefaultDropAction(Qt::MoveAction);
    }

    /// Можно ли начать перенос строки (обычно только для поля с writer-ом).
    std::function<bool(const QString&)> canStartDrag;
    /// (поле, цель, цель — корень, цель — группа, край: -1 выше / 0 внутрь / 1 ниже).
    std::function<bool(const QString&, const QString&, bool, bool, int)> canDrop;
    std::function<void(const QString&, const QString&, bool, bool, int)> dropped;

protected:
    void startDrag(Qt::DropActions supportedActions) override {
        Q_UNUSED(supportedActions);
        QTreeWidgetItem* item = currentItem();
        if (item == nullptr) {
            return;
        }
        const QString name = item->data(0, Qt::UserRole + 2).toString();
        if (name.isEmpty() || !canStartDrag || !canStartDrag(name)) {
            return;
        }
        auto* mime = new QMimeData();
        mime->setData(QLatin1String(kFormStructureMime), name.toUtf8());
        auto* drag = new QDrag(this);
        drag->setMimeData(mime);
        const QPixmap pixmap = item->icon(0).pixmap(QSize(16, 16));
        if (!pixmap.isNull()) {
            drag->setPixmap(pixmap);
        }
        drag->exec(Qt::MoveAction);
    }

    void dragEnterEvent(QDragEnterEvent* event) override {
        if (draggedStructureItemName(event->mimeData()).isEmpty()) {
            event->ignore();
            return;
        }
        event->setDropAction(Qt::MoveAction);
        event->accept();
    }

    void dragMoveEvent(QDragMoveEvent* event) override {
        const QString name = draggedStructureItemName(event->mimeData());
        if (name.isEmpty()) {
            event->ignore();
            return;
        }
        QString targetName;
        bool targetRoot = false;
        bool targetGroup = false;
        int edge = 0;
        if (!targetAt(event->position().toPoint(), &targetName, &targetRoot, &targetGroup,
                      &edge) ||
            !canDrop || !canDrop(name, targetName, targetRoot, targetGroup, edge)) {
            event->ignore();
            return;
        }
        event->setDropAction(Qt::MoveAction);
        event->accept();
    }

    void dragLeaveEvent(QDragLeaveEvent* event) override {
        event->accept();
    }

    void dropEvent(QDropEvent* event) override {
        const QString name = draggedStructureItemName(event->mimeData());
        if (name.isEmpty()) {
            event->ignore();
            return;
        }
        QString targetName;
        bool targetRoot = false;
        bool targetGroup = false;
        int edge = 0;
        if (!targetAt(event->position().toPoint(), &targetName, &targetRoot, &targetGroup,
                      &edge) ||
            !canDrop || !canDrop(name, targetName, targetRoot, targetGroup, edge)) {
            event->ignore();
            return;
        }
        event->setDropAction(Qt::MoveAction);
        event->accept();
        // Писатель перечитывает форму и пересобирает дерево: вызываем его уже
        // после возврата из dropEvent, как старый редактор формы (ADR-0168).
        QTimer::singleShot(0, this, [this, name, targetName, targetRoot, targetGroup, edge] {
            if (dropped) {
                dropped(name, targetName, targetRoot, targetGroup, edge);
            }
        });
    }

private:
    bool targetAt(const QPoint& position, QString* name, bool* root, bool* group,
                  int* edge) const {
        QTreeWidgetItem* item = itemAt(position);
        if (item == nullptr) {
            return false;
        }
        const auto pointer = item->data(0, Qt::UserRole).value<qulonglong>();
        *root = pointer == 0;
        *group = pointer != 0 && item->data(0, Qt::UserRole + 3).toInt() ==
                                     static_cast<int>(v8::form::ItemType::Group);
        *name = *root ? QString() : item->data(0, Qt::UserRole + 2).toString();
        *edge = 0;
        if (!*root) {
            const QRect rect = visualItemRect(item);
            const int margin = std::max(4, rect.height() / 4);
            if (position.y() < rect.top() + margin) {
                *edge = -1;
            } else if (position.y() > rect.bottom() - margin) {
                *edge = 1;
            }
        }
        return true;
    }
};

QString elementKindDescription(FormView::ElementKind kind) {
    switch (kind) {
    case FormView::ElementKind::Field:
        return QStringLiteral("поле ввода, связанное с реквизитом формы");
    case FormView::ElementKind::UsualGroup:
        return QStringLiteral("обычная группа для будущих элементов");
    case FormView::ElementKind::Button:
        return QStringLiteral("кнопка с командой формы");
    case FormView::ElementKind::Decoration:
        return QStringLiteral("надпись-декорация");
    case FormView::ElementKind::Pages:
        return QStringLiteral("группа страниц с вкладками");
    case FormView::ElementKind::Page:
        return QStringLiteral("страница выбранной группы страниц");
    }
    return QString();
}

/// Небольшой диалог «какой вид элемента добавить».  Он не спрашивает имя и
/// свойства — это делают прежние диалоги писателей; выбор здесь только
/// направляет в нужный из них, как палитра элементов в Nexo BSL.
class FormElementPickerDialog final : public QDialog {
public:
    FormElementPickerDialog(const QList<FormView::ElementKind>& kinds, QWidget* parent)
        : QDialog(parent) {
        setObjectName(QStringLiteral("formElementPickerDialog"));
        setWindowTitle(QStringLiteral("Добавить элемент формы"));
        auto* layout = new QVBoxLayout(this);
        auto* prompt = new QLabel(QStringLiteral("Выберите вид элемента:"), this);
        layout->addWidget(prompt);
        list_ = new QListWidget(this);
        list_->setObjectName(QStringLiteral("formElementPickerList"));
        list_->setSelectionMode(QAbstractItemView::SingleSelection);
        for (FormView::ElementKind kind : kinds) {
            auto* item = new QListWidgetItem(
                FormView::elementKindLabel(kind) + QStringLiteral(" — ") +
                    elementKindDescription(kind),
                list_);
            item->setData(Qt::UserRole, static_cast<int>(kind));
        }
        layout->addWidget(list_, 1);
        auto* buttons =
            new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Добавить"));
        buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("Отмена"));
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(list_, &QListWidget::itemSelectionChanged, this, [this, buttons] {
            buttons->button(QDialogButtonBox::Ok)->setEnabled(list_->currentItem() != nullptr);
        });
        connect(list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) {
            accept();
        });
        if (list_->count() > 0) {
            list_->setCurrentRow(0);
        }
        resize(520, 330);
    }

    bool selectedKind(FormView::ElementKind* kind) const {
        const QListWidgetItem* item = list_->currentItem();
        if (item == nullptr) {
            return false;
        }
        *kind = static_cast<FormView::ElementKind>(item->data(Qt::UserRole).toInt());
        return true;
    }

private:
    QListWidget* list_ = nullptr;
};

} // namespace

/// Одна правка формы: снимок до неё снимается до вызова писателя, после
/// возврата байты сравниваются и при изменении кладутся в undo-стек.  Сами
/// писатели не меняются: история оборачивает вызов, как раньше оболочка
/// оборачивала запись формы.
class FormView::HistoryGuard final {
public:
    explicit HistoryGuard(FormView* view, bool savePendingModule = true) : view_(view) {
        if (!view_->historyAvailable()) {
            return;
        }
        if (savePendingModule && view_->externalEditing_ && view_->isModuleModified()) {
            // Писатель формы сам сохранит несохранённый модуль.  Снимок файла
            // до этого текста сделал бы «Отменить» потерей модуля, поэтому
            // историю структурных правок на время несохранённого модуля не
            // продолжаем: у текста модуля собственный стек отмены.
            view_->clearHistory();
            return;
        }
        active_ = view_->captureHistorySnapshot(&before_);
    }

    ~HistoryGuard() {
        if (!active_) {
            return;
        }
        QByteArray after;
        if (!view_->captureHistorySnapshot(&after) || after == before_) {
            return;
        }
        view_->pushHistoryState(before_);
    }

    HistoryGuard(const HistoryGuard&) = delete;
    HistoryGuard& operator=(const HistoryGuard&) = delete;

private:
    FormView* view_;
    QByteArray before_;
    bool active_ = false;
};

FormView::FormView(QWidget* parent, ObjectInspector* sharedInspector) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 10, 12, 10);
    layout->setSpacing(v8::shell::spacing());

    // Заголовка формы здесь нет: имя уже стоит и в заголовке окна, и на
    // закладке «Форма», а в 1С над формой его не повторяют.  Остаётся одна
    // строка-подсказка: режим, элемент и версия формы.
    hint_ = v8::shell::label(QString(), v8::shell::LabelRole::Hint, this);
    hint_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    tabs_ = new QTabWidget(this);
    tabs_->setObjectName(QStringLiteral("formMainTabs"));
    // «Форма», «Модуль» и «XML» — нижняя полоса рабочего места, как в
    // Nexo BSL и Конфигураторе 1С.  Реквизиты и команды больше не отбирают
    // эту полосу: они живут в верхней половине экрана «Форма».
    tabs_->setTabPosition(QTabWidget::South);

    formPage_ = new QWidget(tabs_);
    auto* formLayout = new QVBoxLayout(formPage_);
    formLayout->setContentsMargins(0, 0, 0, 0);

    designSplitter_ = new QSplitter(Qt::Vertical, formPage_);
    designSplitter_->setObjectName(QStringLiteral("formDesignSplitter"));
    auto* splitter = new QSplitter(Qt::Horizontal, designSplitter_);

    // Дерево элементов — левая половина верхней панели, таблицы реквизитов и
    // команд — правая.  Это компоновка Nexo BSL и Конфигуратора 1С; в
    // отличие от отдельного дока она не отнимает высоту у предпросмотра и не
    // исчезает, если открыть закладку объектов метаданных.
    structurePanel_ = new QWidget(this);
    auto* leftPanel = structurePanel_;
    // 260, а не 460: в окне 1280 конфигуратор отдаёт форме подокно ~560 px, и
    // жёсткие 460 оставляли предпросмотру 90 px — форма из базы выглядела
    // обрезанной, хотя сетка считалась верно.  Панель элементов уступает
    // предпросмотру, а не наоборот.
    leftPanel->setMinimumWidth(240);
    auto* leftLayout = new QVBoxLayout(leftPanel);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(6);
    // Панель «Элементы» — одна страница.  В док-режиме её забирает оболочка,
    // и заголовок дока «Структура формы» уже называет содержимое: закладка
    // с единственной страницей ничего не переключает и только дублировала бы
    // заголовок.  Вдобавок Qlementine рисует подписи нижних закладок
    // зеркально (та же причина, по которой закладки вертикальных доков
    // переведены наверх, ADR-0167).  Поэтому закладки остаются только у
    // одиночного вида формы: «Элементы» и «Свойства» — два разных окна,
    // как в Конфигураторе 1С.
    auto* elementsPage = new QWidget(leftPanel);
    auto* elementsLayout = new QVBoxLayout(elementsPage);
    elementsLayout->setContentsMargins(0, 0, 0, 0);
    elementsLayout->setSpacing(2);
    structureFilter_ =
        new v8::shell::TreeFilterEdit(QStringLiteral("Поиск по элементам формы…"),
                                      elementsPage);
    structureFilter_->setObjectName(QStringLiteral("formViewStructureSearch"));
    auto* structureTree = new FormStructureTree(elementsPage);
    tree_ = structureTree;
    tree_->setHeaderLabels({QStringLiteral("Элемент"), QStringLiteral("Вид")});
    tree_->setColumnWidth(0, 200);
    tree_->header()->setStretchLastSection(true);
    tree_->setMinimumWidth(200);
    tree_->setRootIsDecorated(true);
    tree_->setUniformRowHeights(true);
    tree_->setAlternatingRowColors(true);
    tree_->setMinimumHeight(150);
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    tree_->installEventFilter(this);
    structureTree->canStartDrag = [this](const QString& name) {
        return canDragStructureItem(name);
    };
    structureTree->canDrop = [this](const QString& name, const QString& targetName,
                                    bool targetRoot, bool targetGroup, int edge) {
        return canDropStructureField(name, targetName, targetRoot, targetGroup, edge);
    };
    structureTree->dropped = [this](const QString& name, const QString& targetName,
                                    bool targetRoot, bool targetGroup, int edge) {
        dropStructureField(name, targetName, targetRoot, targetGroup, edge);
    };
    auto* structureTools = new QHBoxLayout();
    addElementButton_ =
        new QPushButton(QStringLiteral("Добавить элемент…"), elementsPage);
    addElementButton_->setObjectName(QStringLiteral("formAddElementButton"));
    addElementButton_->setToolTip(
        QStringLiteral("Выбрать вид элемента и открыть его диалог добавления"));
    addElementButton_->setVisible(false);
    structureTools->addWidget(addElementButton_);
    structureTools->addStretch(1);
    elementsLayout->addLayout(structureTools);
    elementsLayout->addWidget(structureFilter_);
    elementsLayout->addWidget(tree_, 1);

    dataTabs_ = new QTabWidget(splitter);
    dataTabs_->setObjectName(QStringLiteral("formDataTabs"));
    dataTabs_->setTabPosition(QTabWidget::South);
    dataTabs_->setDocumentMode(true);
    dataTabs_->setMinimumHeight(160);

    objectInspector_ = sharedInspector;
    if (objectInspector_ == nullptr) {
        objectInspector_ = new ObjectInspector(leftPanel);
        objectInspector_->setObjectName(QStringLiteral("objectInspector"));
    }

    if (sharedInspector == nullptr) {
        // Одиночный вид формы: дерево и инспектор — закладки одного окна,
        // как в Конфигураторе 1С; вкладки снизу, чтобы не отнимать высоту
        // у списка.  Рисует их Qlementine: своих таблиц стилей у закладок
        // больше нет.
        leftTabs_ = new QTabWidget(leftPanel);
        leftTabs_->setObjectName(QStringLiteral("formLeftTabs"));
        leftTabs_->setTabPosition(QTabWidget::South);
        leftTabs_->setDocumentMode(true);
        leftTabs_->setUsesScrollButtons(true);
        leftTabs_->setElideMode(Qt::ElideRight);
        leftTabs_->addTab(elementsPage, QStringLiteral("Элементы"));
        if (sharedInspector == nullptr) {
            leftTabs_->addTab(objectInspector_, QStringLiteral("Свойства"));
        }
        leftLayout->addWidget(leftTabs_, 1);
    } else {
        // В рабочем месте оболочки у инспектора уже есть своя правая панель:
        // дереву элементов закладка не нужна, оно занимает всю левую колонку.
        leftLayout->addWidget(elementsPage, 1);
    }

    previewPanel_ = new QWidget(designSplitter_);
    previewPanel_->setMinimumWidth(280);
    auto* previewPanelLayout = new QVBoxLayout(previewPanel_);
    previewPanelLayout->setContentsMargins(0, 0, 0, 0);
    previewArea_ = new QScrollArea(previewPanel_);
    previewArea_->setObjectName(QStringLiteral("formPreviewArea"));
    previewArea_->setWidgetResizable(true);
    previewArea_->setFrameShape(QFrame::NoFrame);
    previewPanelLayout->addWidget(previewArea_);
    selectionOverlay_ = new FormSelectionOverlay(previewArea_->viewport());

    splitter->addWidget(leftPanel);
    splitter->addWidget(dataTabs_);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({300, 760});
    designSplitter_->addWidget(splitter);
    designSplitter_->addWidget(previewPanel_);
    designSplitter_->setStretchFactor(0, 0);
    designSplitter_->setStretchFactor(1, 1);
    // Стартовую границу выберем по фактической высоте окна ниже: таблице
    // реквизитов на 1920×1034 хватает всех строк, а на 1280×840 предпросмотр
    // сохраняет достаточную высоту.  Пользователь может перетащить границу.
    designSplitter_->setSizes({220, 600});
    formLayout->addWidget(designSplitter_);
    QTimer::singleShot(0, this, [this] {
        if (designSplitter_ == nullptr || !designSplitter_->isVisible()) {
            return;
        }
        const int total = designSplitter_->height();
        if (total < 300) {
            return;
        }
        const int top = std::clamp(total - 470, 180, 340);
        designSplitter_->setSizes({top, total - top});
    });
    tabs_->addTab(formPage_, QStringLiteral("Форма"));

    connect(tree_, &QTreeWidget::itemSelectionChanged, this, [this] {
        QTreeWidgetItem* node = tree_->currentItem();
        if (node == nullptr) {
            return;
        }
        const auto pointer = node->data(0, Qt::UserRole).value<qulonglong>();
        if (pointer != 0) {
            selectItem(reinterpret_cast<const v8::form::Item*>(pointer));
        } else if (node == tree_->topLevelItem(0)) {
            // Строка «Форма» — не элемент: панель показывает саму форму.
            selectForm();
        }
    });
    if (sharedInspector == nullptr) {
        connect(objectInspector_, &ObjectInspector::propertyChanged, this,
                [this](const QString& key, const QVariant& value) {
                    applyInspectorProperty(key, value);
                });
        connect(objectInspector_, &ObjectInspector::eventHandlerChanged, this,
                [this](const QString& name, const QString& handler) {
                    applyEventHandler(name, handler);
                });
        connect(objectInspector_, &ObjectInspector::saveRequested, this,
                [this] { saveSelectedFormItem(); });
        connect(objectInspector_, &ObjectInspector::revertRequested, this,
                [this] { revertInspector(); });
    }
    connect(tree_, &QTreeWidget::customContextMenuRequested, this,
            [this](const QPoint& position) { showStructureMenu(position); });
    connect(addElementButton_, &QPushButton::clicked, this,
            [this] { openAddElementPicker(); });
    connect(structureFilter_, &QLineEdit::textChanged, this,
            [this](const QString& text) { applyStructureFilter(text); });
    connect(structureFilter_, &QLineEdit::returnPressed, this, [this] {
        if (!selectFirstVisibleItem()) {
            hint_->setText(QStringLiteral("В структуре формы ничего не найдено."));
        }
    });
    connect(previewArea_->verticalScrollBar(), &QScrollBar::valueChanged, this,
            [this](int) {
                if (selectedItem_ != nullptr) {
                    auto it = widgets_.constFind(reinterpret_cast<quintptr>(selectedItem_));
                    if (it != widgets_.constEnd()) {
                        highlightWidget(it.value());
                    }
                }
            });
    connect(previewArea_->horizontalScrollBar(), &QScrollBar::valueChanged, this,
            [this](int) {
                if (selectedItem_ != nullptr) {
                    auto it = widgets_.constFind(reinterpret_cast<quintptr>(selectedItem_));
                    if (it != widgets_.constEnd()) {
                        highlightWidget(it.value());
                    }
                }
            });

    auto* attributesPage = new QWidget(dataTabs_);
    auto* attributesLayout = new QVBoxLayout(attributesPage);
    attributesLayout->setContentsMargins(0, 0, 0, 0);
    attributes_ = new QTreeWidget(attributesPage);
    attributes_->setObjectName(QStringLiteral("formAttributesTable"));
    attributes_->setColumnCount(5);
    attributes_->setHeaderLabels({QStringLiteral("Реквизит"), QStringLiteral("Синоним"),
                                  QStringLiteral("На форме"),
                                  QStringLiteral("Использовать всегда"),
                                  QStringLiteral("Тип")});
    attributes_->setRootIsDecorated(true);
    attributes_->setIndentation(16);
    attributes_->setUniformRowHeights(true);
    QHeaderView* attributesHeader = attributes_->header();
    attributesHeader->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    attributesHeader->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    attributesHeader->setSectionResizeMode(2, QHeaderView::Fixed);
    attributesHeader->resizeSection(2, 76);
    attributesHeader->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    attributesHeader->setSectionResizeMode(4, QHeaderView::Stretch);
    attributes_->setSelectionBehavior(QAbstractItemView::SelectRows);
    attributes_->setSelectionMode(QAbstractItemView::SingleSelection);
    attributes_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    attributes_->setContextMenuPolicy(Qt::CustomContextMenu);
    attributesLayout->addWidget(attributes_);
    auto* attributesButtons = new QHBoxLayout();
    addAttributeButton_ =
        new QPushButton(QStringLiteral("Добавить реквизит…"), attributesPage);
    addAttributeButton_->setObjectName(QStringLiteral("addFormAttributeButton"));
    addAttributeButton_->setVisible(false);
    attributesButtons->addWidget(addAttributeButton_);
    editAttributeButton_ =
        new QPushButton(QStringLiteral("Изменить реквизит…"), attributesPage);
    editAttributeButton_->setObjectName(QStringLiteral("editFormAttributeButton"));
    editAttributeButton_->setVisible(false);
    attributesButtons->addWidget(editAttributeButton_);
    removeAttributeButton_ =
        new QPushButton(QStringLiteral("Удалить реквизит…"), attributesPage);
    removeAttributeButton_->setObjectName(QStringLiteral("removeFormAttributeButton"));
    removeAttributeButton_->setVisible(false);
    attributesButtons->addWidget(removeAttributeButton_);
    attributesButtons->addStretch(1);
    attributesLayout->addLayout(attributesButtons);
    connect(addAttributeButton_, &QPushButton::clicked, this, [this] {
        if (addAttributeHandler_ != nullptr) {
            const HistoryGuard history(this);
            addAttributeHandler_();
        }
    });
    connect(editAttributeButton_, &QPushButton::clicked, this,
            [this] { editSelectedAttribute(); });
    connect(removeAttributeButton_, &QPushButton::clicked, this,
            [this] { removeSelectedAttribute(); });
    connect(attributes_, &QTreeWidget::itemSelectionChanged, this,
            [this] { updateAttributeButtons(); });
    connect(attributes_, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem* item, int column) {
        if (item == nullptr || column != 0 || item->parent() != nullptr ||
            item->data(0, Qt::UserRole).toString().isEmpty() ||
            editAttributeHandler_ == nullptr) {
            return;
        }
        const HistoryGuard history(this);
        editAttributeHandler_(item->data(0, Qt::UserRole).toString());
    });
    connect(attributes_, &QTreeWidget::customContextMenuRequested, this,
            [this](const QPoint& position) { showAttributesMenu(position); });
    connect(attributes_, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
        if (item != nullptr && item->parent() == nullptr) {
            expandedAttributeColumns_.insert(item->data(0, Qt::UserRole).toString());
        }
    });
    connect(attributes_, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* item) {
        if (item != nullptr && item->parent() == nullptr) {
            expandedAttributeColumns_.erase(item->data(0, Qt::UserRole).toString());
        }
    });
    connect(attributes_, &QTreeWidget::itemChanged, this,
            [this](QTreeWidgetItem* item, int column) {
        if (item == nullptr || column != 3 || item->parent() == nullptr) {
            return;
        }
        const QString attribute = item->parent()->data(0, Qt::UserRole).toString();
        const QString columnName = item->data(0, Qt::UserRole + 2).toString();
        const bool useAlways = item->checkState(3) == Qt::Checked;
        if (attribute.isEmpty() || columnName.isEmpty() ||
            useAlwaysHandler_ == nullptr) {
            return;
        }
        // Обработчик перечитывает форму: удалять элемент дерева внутри его
        // собственного сигнала нельзя.  Откладываем на следующий цикл цикла
        // событий — галочка уже показывает запрошенное значение.
        QTimer::singleShot(0, this,
                           [this, attribute, columnName, useAlways] {
                               applyAttributeUseAlways(attribute, columnName, useAlways);
                           });
    });
    dataTabs_->addTab(attributesPage, QStringLiteral("Реквизиты"));

    auto* commandsPage = new QWidget(dataTabs_);
    auto* commandsLayout = new QVBoxLayout(commandsPage);
    commandsLayout->setContentsMargins(0, 0, 0, 0);
    commands_ = new QTableWidget(0, 3, commandsPage);
    commands_->setObjectName(QStringLiteral("formCommandsTable"));
    commands_->setHorizontalHeaderLabels(
        {QStringLiteral("Команда"), QStringLiteral("Синоним"), QStringLiteral("Обработчик")});
    commands_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    commands_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    commands_->horizontalHeader()->setStretchLastSection(true);
    commands_->verticalHeader()->setVisible(false);
    commands_->setSelectionBehavior(QAbstractItemView::SelectRows);
    commands_->setSelectionMode(QAbstractItemView::SingleSelection);
    commands_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    commands_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(commands_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (!externalEditing_) {
            return;
        }
        QTableWidgetItem* item = commands_->item(row, 0);
        if (item == nullptr || item->data(Qt::UserRole).toString().isEmpty()) {
            return;
        }
        editCommand(item->data(Qt::UserRole).toString());
    });
    connect(commands_, &QTableWidget::customContextMenuRequested, this,
            [this](const QPoint& position) { showCommandsMenu(position); });
    commandsLayout->addWidget(commands_);
    auto* commandButtons = new QHBoxLayout();
    addCommandButton_ =
        new QPushButton(QStringLiteral("Добавить команду…"), commandsPage);
    addCommandButton_->setObjectName(QStringLiteral("addFormCommandButton"));
    addCommandButton_->setVisible(false);
    commandButtons->addWidget(addCommandButton_);
    commandButtons->addStretch(1);
    commandsLayout->addLayout(commandButtons);
    connect(addCommandButton_, &QPushButton::clicked, this, [this] {
        if (addCommandHandler_ != nullptr) {
            const HistoryGuard history(this);
            addCommandHandler_();
        }
    });
    dataTabs_->addTab(commandsPage, QStringLiteral("Команды"));

    modulePage_ = new QWidget(tabs_);
    auto* moduleLayout = new QVBoxLayout(modulePage_);
    moduleLayout->setContentsMargins(0, 0, 0, 0);
    module_ = new BslEditor(modulePage_);
    module_->setObjectName(QStringLiteral("formModuleEditor"));
    QFont moduleFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    moduleFont.setPointSize(11);
    module_->setFont(moduleFont);
    module_->setLineWrapMode(QPlainTextEdit::NoWrap);
    module_->setReadOnly(true);
    moduleHint_ = v8::shell::label(
        QStringLiteral("Модуль внешней формы пишется в файл .epf/.erf: Ctrl+S или «Сохранить "
                       "модуль». Несохранённый текст модуля сохраняется перед правкой "
                       "элементов, реквизитов и команд."),
        v8::shell::LabelRole::Hint, modulePage_);
    moduleHint_->setObjectName(QStringLiteral("formModuleHint"));
    moduleHint_->setWordWrap(true);
    moduleHint_->setVisible(false);
    saveModuleButton_ = new QPushButton(QStringLiteral("Сохранить модуль"), modulePage_);
    saveModuleButton_->setObjectName(QStringLiteral("saveFormModuleButton"));
    saveModuleButton_->setVisible(false);
    auto* moduleButtons = new QHBoxLayout();
    moduleButtons->addWidget(saveModuleButton_);
    moduleButtons->addWidget(moduleHint_, 1);
    moduleLayout->addWidget(module_);
    moduleLayout->addLayout(moduleButtons);
    tabs_->addTab(modulePage_, QStringLiteral("Модуль"));
    connect(saveModuleButton_, &QPushButton::clicked, this, [this] { saveModuleEditor(); });
    connect(module_->document(), &QTextDocument::modificationChanged, this,
            [this](bool dirty) { updateModuleDirtyUi(dirty); });

    xmlPage_ = new QWidget(tabs_);
    auto* xmlLayout = new QVBoxLayout(xmlPage_);
    xmlLayout->setContentsMargins(0, 0, 0, 0);
    xmlHint_ = v8::shell::label(QString(), v8::shell::LabelRole::Hint, xmlPage_);
    xmlHint_->setObjectName(QStringLiteral("formXmlHint"));
    xmlHint_->setWordWrap(true);
    xmlView_ = new QPlainTextEdit(xmlPage_);
    xmlView_->setObjectName(QStringLiteral("formXmlView"));
    xmlView_->setReadOnly(true);
    xmlView_->setLineWrapMode(QPlainTextEdit::NoWrap);
    QFont xmlFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    xmlFont.setPointSize(11);
    xmlView_->setFont(xmlFont);
    xmlLayout->addWidget(xmlHint_);
    xmlLayout->addWidget(xmlView_, 1);
    tabs_->addTab(xmlPage_, QStringLiteral("XML"));

    layout->addWidget(hint_);
    layout->addWidget(tabs_, 1);
}

void FormView::setForm(const v8::form::Form& form, const QString& title,
                       const QString& elementName) {
    v8::form::Form next = form;
    if (!objectInfo_.name.empty()) {
        v8::form::applyObjectInfo(objectInfo_, &next);
    }
    // Двоичная форма ссылается на стиль GUID-ом; имя элемента стиля знает
    // конфигурация, и без него серых панелей и служебных цветов не видно.
    v8::form::applyStyleNames(styleNames_, &next);
    // Определяемый тип (`{"#",guid}`) раскрывается в имя типа: денежные суммы
    // становятся числами и показывают «0», как в 1С.
    v8::form::applyAttributeTypeNames(typeNameResolver_, &next);
    // У XML-выгрузки модуль формы лежит рядом (`Ext/Form/Module.bsl`), а сам
    // `Form.xml` его не содержит: без чтения файла вкладка «Модуль» была бы
    // пустой, а панель свойств утверждала бы «модуль пуст» (ADR-0196).
    if (next.moduleText.empty() &&
        elementName.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive)) {
        QFile moduleFile(QFileInfo(elementName).dir().filePath(
            QStringLiteral("Form/Module.bsl")));
        if (moduleFile.open(QIODevice::ReadOnly)) {
            next.moduleText = v8::metadata::normalizeFormModule(
                QString::fromUtf8(moduleFile.readAll()).toStdU16String());
        }
    }
    form_ = next;
    savedForm_ = next;
    // Имена типов реквизитов формы (GUID → «СправочникСсылка.Валюты») владелец
    // окна задаёт до загрузки формы, применить их можно только к загруженной:
    // без этого шага реквизит-ссылка оставался без вида значения, и таблица
    // поля-ссылки рисовалась текстом, а не ссылкой (ADR-0230).
    if (typeNameResolver_) {
        v8::form::applyAttributeTypeNames(typeNameResolver_, &form_);
        savedForm_ = form_;
    }
    title_ = title;
    elementName_ = elementName;
    // История принадлежит открытому источнику.  Перечитывание той же формы
    // после записи (setForm вызывается оболочкой) стек не сбрасывает; новый
    // файл/форма с другим ключом начинают историю заново.
    // Заголовок вкладки может отличаться от имени формы (синоним из дерева
    // против `entry.name`), поэтому ключ источника — только элемент/путь.
    const QString historyKey = elementName_;
    if (!historyInitialized_ || historyKey != historySourceKey_) {
        undoHistory_.clear();
        redoHistory_.clear();
        historySourceKey_ = historyKey;
        historyInitialized_ = true;
        historyError_.clear();
        expandedAttributeColumns_.clear();
    }
    selectedItem_ = nullptr;
    formSelected_ = false;

    const bool xmlSource =
        elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive);
    // Форма из базы правится, когда оболочка дала писатели элементов: у
    // справочника и документа они общие (ADR-0067, ADR-0165, ADR-0177).
    const bool canAddField = addFieldHandler_ != nullptr;
    const bool canEditDatabaseForm =
        addGroupHandler_ != nullptr || addButtonHandler_ != nullptr ||
        addDecorationHandler_ != nullptr || addPagesHandler_ != nullptr ||
        removeItemHandler_ != nullptr || moveItemHandler_ != nullptr;
    QString hint = xmlSource ? QStringLiteral("Форма из выгрузки")
                   : externalEditing_
                       ? QStringLiteral("Управляемая форма внешнего объекта · элементы, "
                                        "реквизиты, команды и модуль правятся в файле "
                                        ".epf/.erf")
                   : canEditDatabaseForm
                       ? QStringLiteral("Управляемая форма из базы · добавление, удаление "
                                        "и порядок элементов")
                   : canAddField
                       ? QStringLiteral("Управляемая форма · можно добавить поле ввода")
                       : QStringLiteral("Просмотр · управляемая форма из базы · правки в превью");
    if (!elementName_.isEmpty()) {
        hint += QStringLiteral(" · элемент ") + elementName_;
    }
    if (xmlSource) {
        hint += QStringLiteral(" · правка: правая кнопка мыши в дереве");
    }
    if (form_.formatVersion > 0) {
        hint += QStringLiteral(" · версия формы %1").arg(form_.formatVersion);
    }
    hint_->setText(hint);
    hint_->setToolTip(hint);
    tree_->setToolTip(xmlSource || canEditDatabaseForm || externalEditing_
                          ? QStringLiteral("Правка: F2 — свойства, Del — удалить, "
                                           "Ctrl+Up/Down — порядок, правая кнопка "
                                           "мыши — добавление")
                      : canAddField
                          ? QStringLiteral("Правая кнопка мыши → «Добавить поле…»")
                          : QStringLiteral("Элементы формы"));

    fillTree();
    fillPreview();
    fillAttributes();
    fillCommands();
    fillModule();
    fillXml();
    updateInspector(nullptr);

    dataTabs_->setTabText(0, QStringLiteral("Реквизиты (%1)").arg(form_.attributes.size()));
    dataTabs_->setTabText(1, QStringLiteral("Команды (%1)").arg(form_.commands.size()));
    updateAddElementUi();
    updateHistoryUi();
}

void FormView::setObjectInfo(const v8::form::ObjectInfo& info) {
    objectInfo_ = info;
}

void FormView::setStyleNames(
    std::vector<std::pair<std::u16string, std::u16string>> names) {
    styleNames_ = std::move(names);
    if (!form_.items.empty() && previewContent_ != nullptr) {
        // Форма могла быть показана до того, как база отдала таблицу стилей.
        v8::form::applyStyleNames(styleNames_, &form_);
        savedForm_ = form_;
        fillPreview();
    }
}

void FormView::setTypeNameResolver(
    std::function<std::u16string(const std::u16string&)> resolver) {
    typeNameResolver_ = std::move(resolver);
    if (!form_.items.empty() && previewContent_ != nullptr) {
        // Форма могла быть показана до того, как база отдала имена типов.
        v8::form::applyAttributeTypeNames(typeNameResolver_, &form_);
        savedForm_ = form_;
        fillPreview();
    }
}

void FormView::setPictureResolver(std::function<QPixmap(const std::u16string&)> resolver) {
    pictureResolver_ = std::move(resolver);
    if (!form_.items.empty() && previewContent_ != nullptr) {
        // База могла открыться позже формы: панель перерисовывается с
        // настоящими пиктограммами.
        fillPreview();
    }
}

QPixmap FormView::itemPicture(const v8::form::Item& item) const {
    return pictureFor(item.picture);
}

QPixmap FormView::pictureFor(const std::u16string& reference) const {
    if (pictureResolver_ == nullptr || reference.empty()) {
        return {};
    }
    return pictureResolver_(reference);
}

void FormView::selectFormPage(int index) {
    if (formPages_ != nullptr && index >= 0 && index < formPages_->count()) {
        activePage_ = index;
        formPages_->setCurrentIndex(index);
    }
}

void FormView::showFormTab() {
    if (tabs_ != nullptr && formPage_ != nullptr) {
        tabs_->setCurrentWidget(formPage_);
    }
}

void FormView::showAttributesTab() {
    if (tabs_ != nullptr && formPage_ != nullptr) {
        tabs_->setCurrentWidget(formPage_);
        if (dataTabs_ != nullptr) {
            dataTabs_->setCurrentIndex(0);
        }
    }
}

void FormView::showCommandsTab() {
    if (tabs_ != nullptr && formPage_ != nullptr) {
        tabs_->setCurrentWidget(formPage_);
        if (dataTabs_ != nullptr) {
            dataTabs_->setCurrentIndex(1);
        }
    }
}

void FormView::showModuleTab() {
    if (tabs_ != nullptr && modulePage_ != nullptr) {
        tabs_->setCurrentWidget(modulePage_);
    }
}

void FormView::showXmlTab() {
    if (tabs_ != nullptr && xmlPage_ != nullptr) {
        tabs_->setCurrentWidget(xmlPage_);
    }
}

QPixmap FormView::grabPreview() const {
    if (previewContent_ == nullptr) {
        return QPixmap();
    }
    return previewContent_->grab();
}

QString FormView::previewGeometryDump() const {
    if (previewContent_ == nullptr) {
        return QString();
    }
    struct Row {
        QString name;
        QString kind;
        QPoint origin;
        QSize size;
    };
    std::vector<Row> rows;
    rows.reserve(std::size_t(widgets_.size()));
    for (auto it = widgets_.constBegin(); it != widgets_.constEnd(); ++it) {
        QWidget* widget = it.value();
        const auto* item = reinterpret_cast<const v8::form::Item*>(it.key());
        // Виджет страницы, которая не открыта, тоже попадает в таблицу: иначе
        // сверять можно было бы только активную страницу.
        if (widget == nullptr || item == nullptr || !previewContent_->isAncestorOf(widget)) {
            continue;
        }
        Row row;
        row.name = item->name.empty() ? QStringLiteral("(без имени)") : toQString(item->name);
        row.kind = itemKindLabel(*item);
        row.origin = widget->mapTo(previewContent_, QPoint(0, 0));
        row.size = widget->size();
        rows.push_back(row);
        // У поля с подписью слева зарегистрирована вся строка; рамка контрола —
        // редактор внутри неё, и сверять с 1С нужно именно его.
        if (auto* fieldRow = dynamic_cast<v8::formui::FieldRow*>(widget)) {
            QWidget* editor = fieldRow->fieldWidget();
            if (editor != nullptr) {
                Row inner;
                inner.name = row.name + QStringLiteral(" · поле");
                inner.kind = row.kind;
                inner.origin = editor->mapTo(previewContent_, QPoint(0, 0));
                inner.size = editor->size();
                rows.push_back(inner);
            }
        }
        // Колонки таблицы — не отдельные виджеты, поэтому без этой ветки в
        // таблице раскладки их не было вовсе и ширины шапки нечем было
        // сверить с окном 1С.  Рамка колонки берётся у шапки.
        if (auto* table = dynamic_cast<v8::formui::Table*>(widget)) {
            QHeaderView* header = table->horizontalHeader();
            const QPoint headerOrigin = header->mapTo(previewContent_, QPoint(0, 0));
            for (const v8::formui::ColumnFrame& column : table->columnFrames()) {
                Row inner;
                inner.name = row.name + QStringLiteral(" · ") +
                             (column.name.empty() ? column.title : toQString(column.name));
                inner.kind = QStringLiteral("Колонка");
                inner.origin = headerOrigin + QPoint(column.x, 0);
                inner.size = QSize(column.width, header->height());
                rows.push_back(inner);
            }
        }
    }
    std::sort(rows.begin(), rows.end(), [](const Row& left, const Row& right) {
        if (left.origin.y() != right.origin.y()) {
            return left.origin.y() < right.origin.y();
        }
        return left.origin.x() < right.origin.x();
    });
    QString text = QStringLiteral("name\tkind\tx\ty\tw\th\n");
    for (const Row& row : rows) {
        text += row.name + QLatin1Char('\t') + row.kind + QLatin1Char('\t') +
                QString::number(row.origin.x()) + QLatin1Char('\t') +
                QString::number(row.origin.y()) + QLatin1Char('\t') +
                QString::number(row.size.width()) + QLatin1Char('\t') +
                QString::number(row.size.height()) + QLatin1Char('\n');
    }
    return text;
}

void FormView::setPreviewWidth(int width) {
    previewFixedWidth_ = width > 0 ? width : 0;
    if (previewContent_ != nullptr && !form_.items.empty()) {
        fillPreview();
    }
}

QString FormView::formModelDump() const {
    struct Row {
        QString path;
        QString name;
        QString kind;
        int type = 0;
        int groupKind = 0;
        int fieldKind = 0;
        int visible = 1;
        int showTitle = 1;
        int titleLocation = 0;
        int representation = 0;
        /// Вид значения поля так, как его видит отрисовка: у поля реквизита
        /// формы тип лежит в `<Attributes>`, и без этого столбца расхождение
        /// «строка неограниченной длины против строки» не видно в модели, а
        /// проявляется только в раскладке (ADR-0230).
        int valueKind = 0;
        /// Вид значения из реквизитов самой формы — то, что сравнимо между
        /// разборами (вид из метаданных объекта в выгрузке формы отсутствует).
        int formKind = 0;
        /// `<MultiLine>` и `<TextEdit>`: первый включает многострочный
        /// редактор, второй его отменяет.
        int multiLine = 0;
        int textEdit = 1;
        /// Объявленные размеры (`<Width>`/`<Height>`, -1 — не заданы) и
        /// растяжение (`<HorizontalStretch>`/`<VerticalStretch>`: -1 —
        /// тега нет, 0 — выключено, 1 — включено).  Это то, из чего раскладка
        /// считает ширины и высоты, и без них расхождение «7 px против 1076»
        /// видно только в таблице раскладки.
        int width = -1;
        int height = -1;
        int hStretch = -1;
        int vStretch = -1;
        /// Пределы ширины: `<MaxWidth>` (-1 — тега нет) и `<AutoMaxWidth>`
        /// (-1 — тега нет, 0 — false, 1 — true).  У кнопки и декорации с
        /// выключенной автомаксимальной шириной `MaxWidth` — единственный
        /// заданный размер, поэтому без этих столбцов расхождение разборов
        /// «ширина 3 против ничего» не видно в модели (ADR-0231).
        int maxWidth = -1;
        int autoMaxWidth = -1;
        /// Ориентация группы (`<Group>` в выгрузке, поле 1 записи
        /// расположения) и её режим: по ним раскладка решает, стоит ли
        /// содержимое в строку или в столбец.  В модели эти числа не
        /// сравнивались, и «ГруппаСсылки» формы «Поиск документа по QR-коду»
        /// собиралась в столбец из одной модели и в строку из другой.
        int orientation = -1;
        int groupMode = -1;
        /// Решение раскладки: стоит ли содержимое группы в строку.  Сырые
        /// `orientation`/`groupMode` два разбора пишут по-разному и при этом
        /// раскладывают одинаково: выгрузка опускает `<Group>` со значением
        /// «как получится» (`-1`), а двоичная запись хранит его явно
        /// (`orientation = 1`, `groupMode = 2`).  Сравнивать нужно решение —
        /// иначе модель шумит там, где раскладка совпадает (`-1/1` у
        /// «ГруппыПреамбулы» авансового отчёта), и молчит там, где расходится
        /// (`groupMode` 2 против 3 у «ГруппыСсылки» формы «Поиск документа по
        /// QR-коду»).  -1 — элемент не группа.
        int horizontal = -1;
        /// Шрифт элемента (`<Font>`), как его видит отрисовка: ссылка на
        /// элемент стиля, кегль в десятых пункта и жирность.  Двоичная форма
        /// ссылается на стиль GUID-ом, выгрузка — именем, и без этого столбца
        /// расхождение «шрифт темы против 11 pt» видно только в раскладке
        /// (надпись «Отсканируйте QR-код…» занимала 249 px против 20,
        /// ADR-0232).
        QString fontStyle;
        int fontHeight = -1;
        int fontBold = -1;
        QString titleFontStyle;
        int titleFontHeight = -1;
        /// Гиперссылка декорации (`<Hyperlink>true</Hyperlink>`): от неё
        /// зависит, рисуется надпись ссылкой или полужирной, а значит и её
        /// ширина в раскладке (ADR-0233).
        int hyperlink = 0;
        /// Путь заголовка группы (`<TitleDataPath>`): заголовок берётся из
        /// реквизита формы, а без него группа подписывается именем.
        QString titleDataPath;
        int children = 0;
        int service = 0;
        QString title;
        QString synonym;
        /// Подпись, которую видит пользователь: заголовок, затем синоним,
        /// затем имя.  Выгрузка материализует `<Title>` там, где двоичная
        /// запись его опускает (у колонки таблицы значений, у поля реквизита
        /// формы), поэтому сравнивать разборы по сырому `title` — это
        /// сравнивать способ записи, а не подпись (ADR-0217).
        QString caption;
        QString dataPath;
    };
    std::vector<Row> rows;
    // Служебные записи (подсказка, контекстное меню) печатаются: их наличие
    // объясняет, почему группа из базы занимает строку, а из выгрузки — нет.
    const std::function<void(const v8::form::Item&, const QString&)> walk =
        [&](const v8::form::Item& item, const QString& parent) {
            Row row;
            row.name = item.name.empty() ? QStringLiteral("(без имени)") : toQString(item.name);
            row.path = parent.isEmpty() ? row.name : parent + QStringLiteral("/") + row.name;
            row.kind = itemKindLabel(item);
            row.type = static_cast<int>(item.type);
            row.groupKind = item.groupKind;
            row.fieldKind = static_cast<int>(item.fieldKind);
            row.visible = item.visible ? 1 : 0;
            row.showTitle = item.showTitle ? 1 : 0;
            row.titleLocation = static_cast<int>(item.titleLocation);
            row.representation = static_cast<int>(item.representation);
            row.valueKind = static_cast<int>(fieldValueKind(item));
            row.formKind = static_cast<int>(formAttributeValueKind(item));
            row.multiLine = item.multiLine ? 1 : 0;
            row.textEdit = item.textEdit ? 1 : 0;
            row.width = item.widthUnits;
            row.height = item.heightUnits;
            row.hStretch = item.hasHorizontalStretch ? (item.horizontalStretch ? 1 : 0) : -1;
            row.vStretch = item.hasVerticalStretch ? (item.verticalStretch ? 1 : 0) : -1;
            row.maxWidth = item.hasMaxWidth ? item.maxWidthUnits : -1;
            row.orientation = item.orientation;
            row.groupMode = item.groupMode;
            // Решение сравнимо только у контейнеров: у группы кнопок и
            // командной панели свой порядок вывода (кнопки приходят от
            // источника команд, а не детьми), и правило раскладки к ним не
            // относится.
            const bool layoutGroup =
                item.type == v8::form::ItemType::Group &&
                (item.groupKind == 3 || item.groupKind == 4 || item.groupKind == 5);
            row.horizontal =
                layoutGroup ? (v8::formui::layout::isHorizontal(item) ? 1 : 0) : -1;
            row.autoMaxWidth =
                item.hasAutoMaxWidth ? (item.autoMaxWidth ? 1 : 0) : -1;
            row.fontStyle = toQString(item.font.styleRef);
            row.fontHeight = item.font.heightTenths;
            row.fontBold = item.font.hasFlags ? (item.font.bold ? 1 : 0) : -1;
            row.titleFontStyle = toQString(item.titleFont.styleRef);
            row.titleFontHeight = item.titleFont.heightTenths;
            row.hyperlink = item.hyperlink ? 1 : 0;
            row.titleDataPath = toQString(item.titleDataPath);
            row.children = int(item.children.size());
            row.service = isServiceItem(item) ? 1 : 0;
            row.title = toQString(item.title);
            row.synonym = toQString(item.synonym);
            row.caption = !row.title.isEmpty()
                              ? row.title
                              : (!row.synonym.isEmpty() ? row.synonym : row.name);
            row.dataPath = toQString(item.dataPath);
            rows.push_back(row);
            for (const v8::form::Item& child : item.children) {
                walk(child, row.path);
            }
        };
    for (const v8::form::Item& item : form_.items) {
        walk(item, QString());
    }
    QString text = QStringLiteral(
        "path\tname\tkind\ttype\tgroupKind\tfieldKind\tvisible\tshowTitle\t"
        "titleLocation\trepresentation\tvalueKind\tformKind\tmultiLine\ttextEdit\t"
        "width\theight\thStretch\tvStretch\tmaxWidth\tautoMaxWidth\t"
        "orientation\tgroupMode\thorizontal\tfontStyle\tfontHeight\tfontBold\t"
        "titleFontStyle\ttitleFontHeight\thyperlink\ttitleDataPath\t"
        "children\tservice\ttitle\tsynonym\t"
        "caption\tdataPath\n");
    for (const Row& row : rows) {
        text += row.path + QLatin1Char('\t') + row.name + QLatin1Char('\t') + row.kind +
                QLatin1Char('\t') + QString::number(row.type) + QLatin1Char('\t') +
                QString::number(row.groupKind) + QLatin1Char('\t') +
                QString::number(row.fieldKind) + QLatin1Char('\t') +
                QString::number(row.visible) + QLatin1Char('\t') +
                QString::number(row.showTitle) + QLatin1Char('\t') +
                QString::number(row.titleLocation) + QLatin1Char('\t') +
                QString::number(row.representation) + QLatin1Char('\t') +
                QString::number(row.valueKind) + QLatin1Char('\t') +
                QString::number(row.formKind) + QLatin1Char('\t') +
                QString::number(row.multiLine) + QLatin1Char('\t') +
                QString::number(row.textEdit) + QLatin1Char('\t') +
                QString::number(row.width) + QLatin1Char('\t') +
                QString::number(row.height) + QLatin1Char('\t') +
                QString::number(row.hStretch) + QLatin1Char('\t') +
                QString::number(row.vStretch) + QLatin1Char('\t') +
                QString::number(row.maxWidth) + QLatin1Char('\t') +
                QString::number(row.autoMaxWidth) + QLatin1Char('\t') +
                QString::number(row.orientation) + QLatin1Char('\t') +
                QString::number(row.groupMode) + QLatin1Char('\t') +
                QString::number(row.horizontal) + QLatin1Char('\t') +
                row.fontStyle + QLatin1Char('\t') +
                QString::number(row.fontHeight) + QLatin1Char('\t') +
                QString::number(row.fontBold) + QLatin1Char('\t') +
                row.titleFontStyle + QLatin1Char('\t') +
                QString::number(row.titleFontHeight) + QLatin1Char('\t') +
                QString::number(row.hyperlink) + QLatin1Char('\t') +
                row.titleDataPath + QLatin1Char('\t') +
                QString::number(row.children) + QLatin1Char('\t') +
                QString::number(row.service) + QLatin1Char('\t') + row.title +
                QLatin1Char('\t') + row.synonym + QLatin1Char('\t') + row.caption +
                QLatin1Char('\t') + row.dataPath + QLatin1Char('\n');
    }
    return text;
}

void FormView::refreshAppearance() {
    fillPreview();
    update();
}

void FormView::fillTree() {
    tree_->clear();
    treeNodes_.clear();
    // В Конфигураторе дерево начинается строкой «Форма», а панель и поля —
    // её дети.  Синтетический корень не привязан к Item, но выбирается: панель
    // свойств показывает по нему свойства и события самой формы (ADR-0196).
    auto* root = new QTreeWidgetItem(tree_);
    root->setText(0, form_.title.empty() ? QStringLiteral("Форма")
                                          : toQString(form_.title));
    root->setText(1, QStringLiteral("Форма"));
    for (const v8::form::Item& item : form_.items) {
        // Командную панель Конфигуратор показывает в дереве (в отличие от
        // контекстного меню и служебных подсказок), поэтому она здесь
        // исключение из isServiceItem.
        if (item.type == v8::form::ItemType::AutoCommandBar || !isServiceItem(item)) {
            addTreeItem(root, item);
        }
    }
    tree_->expandAll();
    applyStructureFilter(structureFilter_ != nullptr ? structureFilter_->text() : QString());
}

void FormView::addTreeItem(QTreeWidgetItem* parent, const v8::form::Item& item) {
    auto* node = parent == nullptr ? new QTreeWidgetItem(tree_) : new QTreeWidgetItem(parent);
    node->setText(0, itemLabel(item));
    node->setText(1, itemKindLabel(item));
    node->setData(0, Qt::UserRole,
                 QVariant::fromValue<qulonglong>(reinterpret_cast<quintptr>(&item)));
    node->setData(0, Qt::UserRole + 2, toQString(item.name));
    node->setData(0, Qt::UserRole + 3, static_cast<int>(item.type));
    treeNodes_.insert(reinterpret_cast<quintptr>(&item), node);

    if (!item.visible) {
        const QBrush grey = palette().mid();
        node->setForeground(0, grey);
        node->setForeground(1, grey);
        node->setText(1, node->text(1) + QStringLiteral(" · скрыт"));
    }
    QString tip;
    if (!item.name.empty()) {
        tip = QStringLiteral("Имя: ") + toQString(item.name);
    }
    if (!item.dataPath.empty()) {
        if (!tip.isEmpty()) {
            tip += QLatin1Char('\n');
        }
        tip += QStringLiteral("DataPath: ") + toQString(item.dataPath);
    }
    if (!item.tooltip.empty()) {
        if (!tip.isEmpty()) {
            tip += QLatin1Char('\n');
        }
        tip += toQString(item.tooltip);
    }
    if (!tip.isEmpty()) {
        node->setToolTip(0, tip);
    }
    for (const v8::form::Item& child : item.children) {
        if (isServiceItem(child)) {
            continue;
        }
        // Дети подменю — такие же элементы формы, как у любой группы: в
        // выгрузке это `<ButtonGroup>` внутри `<Popup>`, в двоичной записи —
        // группа вида 1 с теми же детьми.  Дерево показывает их в обоих
        // разборах: команды выпадающего меню платформа достраивает сама и в
        // описании формы их нет, а группы — есть, и спрятать их значило бы
        // сделать дерево зависимым от источника формы (ADR-0215).
        addTreeItem(node, child);
    }
}

void FormView::registerWidget(const v8::form::Item& item, QWidget* widget) {
    if (widget == nullptr) {
        return;
    }
    const quintptr key = reinterpret_cast<quintptr>(&item);
    widgets_.insert(key, widget);
    widget->setProperty("v8FormItem", QVariant::fromValue<qulonglong>(key));
    widget->installEventFilter(this);
    for (QWidget* child : widget->findChildren<QWidget*>()) {
        child->installEventFilter(this);
    }
}

void FormView::selectItem(const v8::form::Item* item) {
    if (item == nullptr) {
        return;
    }
    selectedItem_ = const_cast<v8::form::Item*>(item);
    formSelected_ = false;
    const quintptr key = reinterpret_cast<quintptr>(item);
    QTreeWidgetItem* node = treeNodes_.value(key, nullptr);
    if (node != nullptr && tree_->currentItem() != node) {
        const QSignalBlocker blocker(tree_);
        tree_->setCurrentItem(node);
    }
    if (node != nullptr && structureFilter_ != nullptr &&
        !structureFilter_->text().trimmed().isEmpty() && node->isHidden()) {
        // Элемент выбран кликом по макету, а фильтр его прячет: показываем
        // строку, иначе дерево и макет расходятся по выделению.
        structureFilter_->clear();
    }
    updateInspector(item);
    auto it = widgets_.constFind(key);
    if (it != widgets_.constEnd()) {
        highlightWidget(it.value());
    } else {
        clearHighlight();
    }
    if (selectionHandler_) {
        selectionHandler_();
    }
    updateAddElementUi();
}

void FormView::selectForm() {
    selectedItem_ = nullptr;
    formSelected_ = true;
    QTreeWidgetItem* root = tree_->topLevelItem(0);
    if (root != nullptr && tree_->currentItem() != root) {
        const QSignalBlocker blocker(tree_);
        tree_->setCurrentItem(root);
    }
    if (root != nullptr && structureFilter_ != nullptr &&
        !structureFilter_->text().trimmed().isEmpty() && root->isHidden()) {
        // Форму выбрали программно, а фильтр прячет её строку: дерево без
        // выделения расходилось бы с панелью.
        structureFilter_->clear();
    }
    clearHighlight();
    updateFormInspector();
    if (selectionHandler_) {
        selectionHandler_();
    }
    updateAddElementUi();
}

void FormView::updateInspector(const v8::form::Item* item) {
    if (objectInspector_ == nullptr) {
        return;
    }
    if (item == nullptr) {
        objectInspector_->clearObject();
        if (leftTabs_ != nullptr && leftTabs_->count() > 1) {
            leftTabs_->setTabText(1, QStringLiteral("Свойства"));
            leftTabs_->setTabEnabled(1, false);
            if (leftTabs_->currentIndex() == 1) {
                leftTabs_->setCurrentIndex(0);
            }
        }
        return;
    }

    const bool xmlSource =
        elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive);
    const bool binarySource = saveItemHandler_ != nullptr && !xmlSource;
    const QString categoryMain = QStringLiteral("Основные");
    const QString categoryBehavior = QStringLiteral("Поведение");
    const QString categoryLayout = QStringLiteral("Раскладка");
    const QString categoryData = QStringLiteral("Данные");
    const QString categoryAppearance = QStringLiteral("Оформление");

    QVector<ObjectInspectorProperty> properties;
    const auto add = [&properties](ObjectInspectorProperty property) {
        properties.push_back(std::move(property));
    };
    const auto textProperty = [&](const QString& key, const QString& label,
                                  const QString& category, const QString& value,
                                  const QString& description = QString()) {
        ObjectInspectorProperty property;
        property.key = key;
        property.label = label;
        property.category = category;
        property.description = description;
        property.kind = ObjectInspectorProperty::Kind::Text;
        property.textValue = value;
        add(std::move(property));
    };
    const auto readOnlyProperty = [&](const QString& key, const QString& label,
                                      const QString& category, const QString& value,
                                      const QString& description = QString()) {
        ObjectInspectorProperty property;
        property.key = key;
        property.label = label;
        property.category = category;
        property.description = description;
        property.kind = ObjectInspectorProperty::Kind::ReadOnly;
        property.textValue = value;
        add(std::move(property));
    };
    const auto boolProperty = [&](const QString& key, const QString& label,
                                  const QString& category, bool value,
                                  bool enabled = true,
                                  const QString& description = QString()) {
        ObjectInspectorProperty property;
        property.key = key;
        property.label = label;
        property.category = category;
        property.description = description;
        property.kind = ObjectInspectorProperty::Kind::Boolean;
        property.boolValue = value;
        property.enabled = enabled;
        add(std::move(property));
    };
    const auto intProperty = [&](const QString& key, const QString& label,
                                 const QString& category, int value, bool automatic,
                                 bool enabled = true,
                                 const QString& description = QString()) {
        ObjectInspectorProperty property;
        property.key = key;
        property.label = label;
        property.category = category;
        property.description = description;
        property.kind = ObjectInspectorProperty::Kind::Integer;
        property.intValue = value;
        property.automatic = automatic;
        property.enabled = enabled;
        add(std::move(property));
    };
    const auto choiceProperty = [&](const QString& key, const QString& label,
                                    const QString& category, int value,
                                    const QStringList& labels,
                                    const QVector<int>& values,
                                    bool enabled = true,
                                    const QString& description = QString()) {
        ObjectInspectorProperty property;
        property.key = key;
        property.label = label;
        property.category = category;
        property.description = description;
        property.kind = ObjectInspectorProperty::Kind::Choice;
        property.intValue = value;
        property.choiceLabels = labels;
        property.choiceValues = values;
        property.enabled = enabled;
        add(std::move(property));
    };

    readOnlyProperty(QStringLiteral("name"), QStringLiteral("Имя"), categoryMain,
                     item->name.empty() ? QStringLiteral("(без имени)")
                                        : toQString(item->name),
                     QStringLiteral("Имя элемента в форме; меняется отдельной командой."));
    readOnlyProperty(QStringLiteral("kind"), QStringLiteral("Вид"), categoryMain,
                     itemKindLabel(*item));
    textProperty(QStringLiteral("title"), QStringLiteral("Заголовок"), categoryMain,
                 toQString(item->title));
    textProperty(QStringLiteral("tooltip"), QStringLiteral("Подсказка"), categoryMain,
                 toQString(item->tooltip));
    if (!item->dataPath.empty()) {
        readOnlyProperty(QStringLiteral("dataPath"), QStringLiteral("Путь к данным"),
                         categoryData, toQString(item->dataPath),
                         QStringLiteral("DataPath из формы. Для поля задаётся при добавлении."));
    }

    boolProperty(QStringLiteral("visible"), QStringLiteral("Видимость"),
                 categoryBehavior, item->visible, xmlSource || item->type == v8::form::ItemType::Field);
    boolProperty(QStringLiteral("enabled"), QStringLiteral("Доступность"),
                 categoryBehavior, item->enabled, xmlSource || item->type == v8::form::ItemType::Field);
    boolProperty(QStringLiteral("readOnly"), QStringLiteral("Только чтение"),
                 categoryBehavior, item->readOnly, xmlSource || item->type == v8::form::ItemType::Field);

    if (item->type == v8::form::ItemType::Field) {
        const QStringList locations = {QStringLiteral("Нет"), QStringLiteral("Авто"),
                                       QStringLiteral("Слева"), QStringLiteral("Сверху"),
                                       QStringLiteral("Справа"), QStringLiteral("Снизу")};
        choiceProperty(QStringLiteral("titleLocation"), QStringLiteral("Положение заголовка"),
                       categoryAppearance, static_cast<int>(item->titleLocation), locations,
                       {0, 1, 2, 3, 4, 5}, true);
        boolProperty(QStringLiteral("multiLine"), QStringLiteral("Многострочное"),
                     categoryAppearance, item->multiLine, xmlSource || binarySource);
        intProperty(QStringLiteral("width"), QStringLiteral("Ширина"), categoryLayout,
                    item->widthUnits > 0 ? item->widthUnits : -1, true);
        intProperty(QStringLiteral("height"), QStringLiteral("Высота"), categoryLayout,
                    item->heightUnits > 0 ? item->heightUnits : -1, true);
    }

    if (item->type == v8::form::ItemType::Group) {
        boolProperty(QStringLiteral("showTitle"), QStringLiteral("Показывать заголовок"),
                     categoryBehavior, item->showTitle, xmlSource || binarySource);
        choiceProperty(QStringLiteral("orientation"), QStringLiteral("Ориентация"),
                       categoryLayout,
                       item->groupMode >= 0 ? item->groupMode
                                            : (item->orientation == 1 ? 1 : 0),
                       {QStringLiteral("Вертикальная"), QStringLiteral("Горизонтальная"),
                        QStringLiteral("Всегда горизонтальная"),
                        QStringLiteral("Горизонтальная при возможности")},
                       {0, 1, 2, 3}, xmlSource || binarySource);
        choiceProperty(QStringLiteral("representation"), QStringLiteral("Оформление"),
                       categoryAppearance, static_cast<int>(item->representation),
                       {QStringLiteral("Нет"), QStringLiteral("Сильная"),
                        QStringLiteral("Слабая"), QStringLiteral("Обычная")},
                       {0, 1, 2, 3}, xmlSource || binarySource);
        choiceProperty(QStringLiteral("behavior"), QStringLiteral("Поведение группы"),
                       categoryBehavior, static_cast<int>(item->behavior),
                       {QStringLiteral("Обычное"), QStringLiteral("Раскрываемое"),
                        QStringLiteral("Всплывающее")},
                       {0, 1, 2}, xmlSource || binarySource);
        boolProperty(QStringLiteral("collapsed"), QStringLiteral("Свёрнута"),
                     categoryBehavior, item->collapsed, xmlSource || binarySource);
        // Свойства записи группы из замера 8.3.27 (ADR-0185): запись проверена
        // только у обычной группы (вид 5), у страницы и группы кнопок те же
        // положения заняты другим — поэтому строки только у обычной группы.
        if (item->groupKind == 5) {
        // Ширина и высота здесь — размеры самой группы, а не предела ширины поля.
        textProperty(QStringLiteral("collapsedTitle"),
                     QStringLiteral("Заголовок свёрнутой"), categoryBehavior,
                     toQString(item->collapsedTitle),
                     QStringLiteral("Заголовок, который платформа показывает у свёрнутой группы."));
        intProperty(QStringLiteral("width"), QStringLiteral("Ширина"), categoryLayout,
                    item->widthUnits > 0 ? item->widthUnits : -1, true);
        intProperty(QStringLiteral("height"), QStringLiteral("Высота"), categoryLayout,
                    item->heightUnits > 0 ? item->heightUnits : -1, true);
        choiceProperty(QStringLiteral("hstretch"),
                       QStringLiteral("Растягивать по горизонтали"), categoryLayout,
                       item->hasHorizontalStretch ? (item->horizontalStretch ? 1 : 0) : 2,
                       {QStringLiteral("Да"), QStringLiteral("Нет"),
                        QStringLiteral("Не задано")},
                       {1, 0, 2}, xmlSource || binarySource);
        choiceProperty(QStringLiteral("vstretch"),
                       QStringLiteral("Растягивать по вертикали"), categoryLayout,
                       item->hasVerticalStretch ? (item->verticalStretch ? 1 : 0) : 2,
                       {QStringLiteral("Да"), QStringLiteral("Нет"),
                        QStringLiteral("Не задано")},
                       {1, 0, 2}, xmlSource || binarySource);
        const QStringList spacingLabels = {
            QStringLiteral("Не задано"), QStringLiteral("Нет"), QStringLiteral("Половина"),
            QStringLiteral("Одинарный"), QStringLiteral("Полтора"), QStringLiteral("Двойной")};
        choiceProperty(QStringLiteral("hspacing"), QStringLiteral("Отступ по горизонтали"),
                       categoryLayout, item->horizontalSpacing < 0 ? 0 : item->horizontalSpacing,
                       spacingLabels, {0, 1, 2, 3, 4, 5}, xmlSource || binarySource);
        choiceProperty(QStringLiteral("vspacing"), QStringLiteral("Отступ по вертикали"),
                       categoryLayout, item->verticalSpacing < 0 ? 0 : item->verticalSpacing,
                       spacingLabels, {0, 1, 2, 3, 4, 5}, xmlSource || binarySource);
        choiceProperty(QStringLiteral("halign"), QStringLiteral("Выравнивание по горизонтали"),
                       categoryAppearance,
                       item->horizontalAlign >= 0 ? item->horizontalAlign : 3,
                       {QStringLiteral("Левое"), QStringLiteral("Центр"),
                        QStringLiteral("Правое"), QStringLiteral("Не задано")},
                       {0, 1, 2, 3}, xmlSource || binarySource);
        choiceProperty(QStringLiteral("valign"), QStringLiteral("Выравнивание по вертикали"),
                       categoryAppearance,
                       item->contentVerticalAlign >= 0 ? item->contentVerticalAlign : 3,
                       {QStringLiteral("Верх"), QStringLiteral("Центр"),
                        QStringLiteral("Низ"), QStringLiteral("Не задано")},
                       {0, 1, 2, 3}, xmlSource || binarySource);
        choiceProperty(QStringLiteral("groupHAlign"),
                       QStringLiteral("Положение по горизонтали"), categoryLayout,
                       item->groupHorizontalAlign >= 0 ? item->groupHorizontalAlign : 3,
                       {QStringLiteral("Левое"), QStringLiteral("Центр"),
                        QStringLiteral("Правое"), QStringLiteral("Не задано")},
                       {0, 1, 2, 3}, xmlSource || binarySource);
        choiceProperty(QStringLiteral("groupVAlign"),
                       QStringLiteral("Положение по вертикали"), categoryLayout,
                       item->groupVerticalAlign >= 0 ? item->groupVerticalAlign : 3,
                       {QStringLiteral("Верх"), QStringLiteral("Центр"),
                        QStringLiteral("Низ"), QStringLiteral("Не задано")},
                       {0, 1, 2, 3}, xmlSource || binarySource);
        choiceProperty(QStringLiteral("throughAlign"), QStringLiteral("Через интервал"),
                       categoryLayout, item->throughAlign >= 0 ? item->throughAlign : 2,
                       {QStringLiteral("Использовать"), QStringLiteral("Не использовать"),
                        QStringLiteral("Не задано")},
                       {0, 1, 2}, xmlSource || binarySource);
        boolProperty(QStringLiteral("showLeftMargin"), QStringLiteral("Левое поле"),
                     categoryLayout, item->showLeftMargin != 0, xmlSource || binarySource);
        choiceProperty(QStringLiteral("childItemsWidth"), QStringLiteral("Ширина колонок"),
                       categoryLayout,
                       item->childItemsWidth >= 0 ? item->childItemsWidth : 0,
                       {QStringLiteral("Не задано"), QStringLiteral("Одинаковая"),
                        QStringLiteral("Левая широкая"), QStringLiteral("Левая самая широкая"),
                        QStringLiteral("Левая узкая"), QStringLiteral("Левая самая узкая")},
                       {0, 1, 2, 3, 4, 5}, xmlSource || binarySource);
        choiceProperty(QStringLiteral("childrenAlign"), QStringLiteral("Выравнивание детей"),
                       categoryLayout, item->childrenAlign >= 0 ? item->childrenAlign : 1,
                       {QStringLiteral("Нет"), QStringLiteral("Элементы слева"),
                        QStringLiteral("Элементы справа, заголовки слева"),
                        QStringLiteral("Элементы и заголовки справа"),
                        QStringLiteral("Заголовки слева, данные автоматически")},
                       {1, 2, 3, 5, 6}, xmlSource || binarySource);
        boolProperty(QStringLiteral("controlRepresentation"),
                     QStringLiteral("Отображать картинкой"), categoryAppearance,
                     item->controlRepresentation == 1, xmlSource || binarySource);
        choiceProperty(QStringLiteral("toolTipRepresentation"),
                       QStringLiteral("Представление подсказки"), categoryBehavior,
                       item->toolTipRepresentation >= 0 ? item->toolTipRepresentation : 0,
                       {QStringLiteral("Авто"), QStringLiteral("Нет"),
                        QStringLiteral("Всплывающая"), QStringLiteral("Кнопкой"),
                        QStringLiteral("Сверху"), QStringLiteral("Слева"),
                        QStringLiteral("Снизу"), QStringLiteral("Справа")},
                       {0, 1, 2, 3, 5, 6, 7, 8}, xmlSource || binarySource);
        textProperty(QStringLiteral("backColor"), QStringLiteral("Фон"), categoryAppearance,
                     toQString(item->backColor),
                     QStringLiteral("Цвет фона группы: #RRGGBB, auto — как на платформе."));
        textProperty(QStringLiteral("titleTextColor"), QStringLiteral("Цвет текста заголовка"),
                     categoryAppearance, toQString(item->textColor),
                     QStringLiteral("Цвет текста заголовка: #RRGGBB, auto — как на платформе."));
        }
    }

    if (item->type == v8::form::ItemType::Button) {
        readOnlyProperty(QStringLiteral("commandName"), QStringLiteral("Команда"),
                         categoryData, toQString(item->commandName));
        readOnlyProperty(QStringLiteral("picture"), QStringLiteral("Картинка"),
                         categoryData, toQString(item->picture));
        readOnlyProperty(QStringLiteral("buttonRepresentation"),
                         QStringLiteral("Представление"), categoryAppearance,
                         toQString(item->buttonRepresentation));
    }

    // Картинка шапки колонки таблицы (`<HeaderPicture>` поля-картинки): в
    // превью её видно, а в инспекторе значения не было — только по нему и
    // сверить, что разбор XML нашёл объявленную пиктограмму.
    if (!item->headerPicture.empty()) {
        readOnlyProperty(QStringLiteral("headerPicture"), QStringLiteral("Картинка шапки"),
                         categoryAppearance, toQString(item->headerPicture));
    }

    objectInspector_->setObject(
        item->name.empty() ? QStringLiteral("(без имени)") : toQString(item->name),
        itemKindLabel(*item), properties, inspectorEvents(*item));
    objectInspector_->setSaveText(xmlSource    ? QStringLiteral("Сохранить XML")
                                  : externalEditing_ ? QStringLiteral("Сохранить в файл")
                                                     : QStringLiteral("Сохранить в базу"));
    objectInspector_->setSaveEnabled(xmlSource || saveItemHandler_ != nullptr);
    objectInspector_->setDirty(false);
    if (leftTabs_ != nullptr) {
        if (leftTabs_->count() > 1) {
            leftTabs_->setTabText(1, QStringLiteral("Свойства: ") +
                                         (item->name.empty() ? QStringLiteral("элемент")
                                                             : toQString(item->name)));
            leftTabs_->setTabEnabled(1, true);
        }
    }

    // Возможности правки (добавить/удалить/переместить) теперь определяются
    // при открытии контекстного меню: отдельной панели кнопок у формы из базы
    // больше нет, как и в Конфигураторе 1С.
}

QVector<ObjectInspectorEvent> FormView::inspectorEvents(const v8::form::Item& item) const {
    QVector<ObjectInspectorEvent> events;
    const bool xmlSource =
        elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive);
    const bool writable = xmlSource || saveItemHandler_ != nullptr;
    const std::u16string tag = v8::form::itemEventTag(item);
    // Назначенные обработчики — в порядке записи формы: платформа дописывает
    // новое событие последним, и панель показывает тот же порядок (ADR-0195).
    for (const v8::form::EventBinding& binding : item.events) {
        ObjectInspectorEvent event;
        event.name = toQString(binding.name);
        event.handler = toQString(binding.handler);
        // Без измеренного GUID-а событие не записать: писатель откажется, а
        // платформа отбросила бы обработчик молча (ADR-0191).
        event.editable = writable && !tag.empty() &&
                         !v8::metadata::formEventGuid(tag, binding.name, false).empty();
        events.push_back(event);
    }
    // Измеренные события вида, которым обработчик ещё не задан: в панели 1С
    // они тоже видны, иначе не догадаться, какие события у элемента бывают.
    for (const std::u16string& name : v8::metadata::formEventNamesForTag(tag)) {
        bool assigned = false;
        for (const v8::form::EventBinding& binding : item.events) {
            if (v8::base::equalsIgnoreCase(binding.name, name)) {
                assigned = true;
                break;
            }
        }
        if (assigned) {
            continue;
        }
        ObjectInspectorEvent event;
        event.name = toQString(name);
        event.editable = writable;
        events.push_back(event);
    }
    return events;
}

QVector<ObjectInspectorEvent> FormView::inspectorFormEvents() const {
    QVector<ObjectInspectorEvent> events;
    const bool xmlSource =
        elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive);
    const bool writable = xmlSource || saveFormSettingsHandler_ != nullptr;
    // Назначенные обработчики идут в порядке записи формы, свободные — в
    // порядке таблицы замеров (ADR-0196).
    for (const v8::form::EventBinding& binding : v8::form::formEventsForPanel(form_)) {
        ObjectInspectorEvent event;
        event.name = toQString(binding.name);
        event.handler = toQString(binding.handler);
        // Свободное событие взято из таблицы замеров, поэтому записывается
        // всегда; назначенное — только если его GUID измерен (ADR-0191).
        event.editable =
            writable && !v8::metadata::formEventGuid(u"Form", binding.name, false).empty();
        events.push_back(event);
    }
    return events;
}

void FormView::updateFormInspector() {
    if (objectInspector_ == nullptr) {
        return;
    }
    const bool xmlSource =
        elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive);
    QVector<ObjectInspectorProperty> properties;
    const auto readOnlyProperty = [&properties](const QString& key, const QString& label,
                                                const QString& category,
                                                const QString& value,
                                                const QString& description) {
        ObjectInspectorProperty property;
        property.key = key;
        property.label = label;
        property.category = category;
        property.description = description;
        property.kind = ObjectInspectorProperty::Kind::ReadOnly;
        property.textValue = value;
        properties.push_back(std::move(property));
    };
    const auto textProperty = [&properties](const QString& key, const QString& label,
                                            const QString& category,
                                            const QString& value,
                                            const QString& description,
                                            bool enabled) {
        ObjectInspectorProperty property;
        property.key = key;
        property.label = label;
        property.category = category;
        property.description = description;
        property.kind = ObjectInspectorProperty::Kind::Text;
        property.textValue = value;
        property.enabled = enabled;
        properties.push_back(std::move(property));
    };
    const auto boolProperty = [&properties](const QString& key, const QString& label,
                                            const QString& category, bool value,
                                            const QString& description,
                                            bool enabled) {
        ObjectInspectorProperty property;
        property.key = key;
        property.label = label;
        property.category = category;
        property.description = description;
        property.kind = ObjectInspectorProperty::Kind::Boolean;
        property.boolValue = value;
        property.enabled = enabled;
        properties.push_back(std::move(property));
    };
    const auto choiceProperty = [&properties](const QString& key, const QString& label,
                                              const QString& category, int value,
                                              const QStringList& labels,
                                              const QVector<int>& values,
                                              const QString& description,
                                              bool enabled) {
        ObjectInspectorProperty property;
        property.key = key;
        property.label = label;
        property.category = category;
        property.description = description;
        property.kind = ObjectInspectorProperty::Kind::Choice;
        property.intValue = value;
        property.choiceLabels = labels;
        property.choiceValues = values;
        property.enabled = enabled;
        properties.push_back(std::move(property));
    };
    const QString categoryMain = QStringLiteral("Основные");
    const QString categoryBehavior = QStringLiteral("Поведение");
    // Правка свойств заголовка возможна и в выгрузке, и в базе: у выгрузки
    // пишется `Form.xml`, у двоичной формы — стадия через обработчик оболочки
    // (замер ADR-0197).
    const bool headerEditable = xmlSource || saveFormSettingsHandler_ != nullptr;

    textProperty(QStringLiteral("formTitle"), QStringLiteral("Заголовок"), categoryMain,
                 toQString(form_.title),
                 QStringLiteral("Собственный заголовок формы; пусто — платформа берёт "
                                "синоним формы."),
                 headerEditable);
    boolProperty(QStringLiteral("formAutoTitle"), QStringLiteral("Автозаголовок"),
                 categoryMain, form_.autoTitle,
                 QStringLiteral("Заголовок по умолчанию: синоним формы, а не собственный "
                                "заголовок."),
                 headerEditable);
    // Положение командной панели — семнадцатое поле заголовка (замер ADR-0191);
    // «Авто» тег не пишет и в выгрузке, и в двоичной форме (замер ADR-0197).
    choiceProperty(QStringLiteral("formCommandBar"), QStringLiteral("Командная панель"),
                   categoryBehavior, form_.commandBarLocation,
                   {QStringLiteral("Нет"), QStringLiteral("Авто"), QStringLiteral("Сверху"),
                    QStringLiteral("Снизу")},
                   {0, 1, 2, 3},
                   QStringLiteral("Положение командной панели формы: Нет, Авто, "
                                  "Сверху или Снизу."),
                   headerEditable);
    choiceProperty(QStringLiteral("formVerticalScroll"),
                   QStringLiteral("Вертикальная прокрутка"), categoryBehavior,
                   v8::form::scrollPolicyCode(form_.verticalScroll),
                   {QStringLiteral("Авто"), QStringLiteral("Использовать"),
                    QStringLiteral("При необходимости"),
                    QStringLiteral("Без растягивания")},
                   {0, 1, 2, 3},
                   QStringLiteral("Прокрутка формы по вертикали; слова выгрузки — "
                                  "auto, use, useIfNecessary, useWithoutStretch."),
                   headerEditable);
    const bool hasModule = !v8::metadata::normalizeFormModule(form_.moduleText).empty();
    readOnlyProperty(QStringLiteral("formModule"), QStringLiteral("Модуль"), categoryMain,
                     hasModule ? QStringLiteral("есть") : QStringLiteral("пуст"),
                     QStringLiteral("Модуль формы: текст лежит во вкладке «Модуль»."));
    readOnlyProperty(QStringLiteral("formVersion"), QStringLiteral("Версия формы"), categoryMain,
                     QString::number(form_.formatVersion),
                     QStringLiteral("Версия сериализации формы: 3 — старые платформы, "
                                    "4 — 8.3."));
    readOnlyProperty(QStringLiteral("formEventCount"), QStringLiteral("Назначено событий"),
                     categoryMain,
                     QString::number(static_cast<int>(form_.events.size())),
                     QStringLiteral("Обработчиков в записи `<Events>` формы."));

    objectInspector_->setObject(title_.isEmpty() ? QStringLiteral("Форма") : title_,
                                QStringLiteral("Форма"), properties,
                                inspectorFormEvents());
    objectInspector_->setSaveText(xmlSource    ? QStringLiteral("Сохранить XML")
                                  : externalEditing_ ? QStringLiteral("Сохранить в файл")
                                                     : QStringLiteral("Сохранить в базу"));
    objectInspector_->setSaveEnabled(xmlSource || saveFormSettingsHandler_ != nullptr);
    objectInspector_->setDirty(false);
    if (leftTabs_ != nullptr && leftTabs_->count() > 1) {
        leftTabs_->setTabText(1, QStringLiteral("Свойства: Форма"));
        leftTabs_->setTabEnabled(1, true);
    }
    if (hint_ != nullptr) {
        hint_->setText(QStringLiteral("Форма: назначено событий %1 · вкладка «События» "
                                      "ставит и снимает обработчики")
                           .arg(static_cast<int>(form_.events.size())));
    }
}

void FormView::applyEventHandler(const QString& name, const QString& handler) {
    std::vector<v8::form::EventBinding>* events = nullptr;
    if (selectedItem_ != nullptr) {
        events = &selectedItem_->events;
    } else if (formSelected_) {
        // События самой формы: запись `<Events>` рядом с `<AutoCommandBar>`.
        events = &form_.events;
    }
    if (events == nullptr || name.isEmpty()) {
        return;
    }
    const std::u16string eventName = name.toStdU16String();
    const std::u16string text = handler.trimmed().toStdU16String();
    const auto it = std::find_if(
        events->begin(), events->end(), [&eventName](const v8::form::EventBinding& binding) {
            return v8::base::equalsIgnoreCase(binding.name, eventName);
        });
    if (text.empty()) {
        if (it == events->end()) {
            return;
        }
        events->erase(it);
    } else if (it != events->end()) {
        if (it->handler == text) {
            return;
        }
        it->handler = text;
    } else {
        // Новое событие — в конец: так же пишет сама платформа.
        events->push_back(v8::form::EventBinding{eventName, text});
    }
    if (objectInspector_ != nullptr) {
        objectInspector_->setDirty(true);
    }
    if (hint_ != nullptr) {
        hint_->setText(text.empty()
                           ? QStringLiteral("Событие %1 без обработчика — "
                                            "модуль формы не изменится").arg(name)
                           : QStringLiteral("Событие %1: %2 — заготовка процедуры "
                                            "появится при сохранении")
                                 .arg(name, toQString(text)));
    }
}

void FormView::refreshTreeItem(const v8::form::Item& item) {
    QTreeWidgetItem* node = treeNodes_.value(reinterpret_cast<quintptr>(&item), nullptr);
    if (node == nullptr) {
        return;
    }
    node->setText(0, itemLabel(item));
    node->setText(1, itemKindLabel(item));
    if (!item.visible) {
        const QBrush grey = palette().mid();
        node->setForeground(0, grey);
        node->setForeground(1, grey);
        node->setText(1, node->text(1) + QStringLiteral(" · скрыт"));
    } else {
        node->setForeground(0, palette().text());
        node->setForeground(1, palette().text());
    }
}

void FormView::applyInspectorProperty(const QString& key, const QVariant& value) {
    if (formSelected_) {
        applyFormInspectorProperty(key, value);
        return;
    }
    if (selectedItem_ == nullptr) {
        return;
    }
    v8::form::Item* item = selectedItem_;
    bool changed = true;
    if (key == QStringLiteral("title")) {
        item->title = value.toString().toStdU16String();
    } else if (key == QStringLiteral("tooltip")) {
        item->tooltip = value.toString().toStdU16String();
    } else if (key == QStringLiteral("visible")) {
        item->visible = value.toBool();
    } else if (key == QStringLiteral("enabled")) {
        item->enabled = value.toBool();
    } else if (key == QStringLiteral("readOnly")) {
        item->readOnly = value.toBool();
    } else if (key == QStringLiteral("titleLocation")) {
        item->titleLocation = static_cast<v8::form::TitleLocation>(value.toInt());
    } else if (key == QStringLiteral("multiLine")) {
        item->multiLine = value.toBool();
    } else if (key == QStringLiteral("width")) {
        item->widthUnits = value.toInt() > 0 ? value.toInt() : -1;
    } else if (key == QStringLiteral("height")) {
        item->heightUnits = value.toInt() > 0 ? value.toInt() : -1;
    } else if (key == QStringLiteral("showTitle")) {
        item->showTitle = value.toBool();
    } else if (key == QStringLiteral("orientation")) {
        // 0 — вертикальная, 1 — горизонтальная, 2 — всегда горизонтальная,
        // 3 — горизонтальная «если помещается» (ADR-0184).
        item->groupMode = value.toInt();
        item->orientation = item->groupMode == 0 ? 0 : 1;
    } else if (key == QStringLiteral("representation")) {
        item->representation = static_cast<v8::form::GroupRepresentation>(value.toInt());
    } else if (key == QStringLiteral("behavior")) {
        item->behavior = static_cast<v8::form::GroupBehavior>(value.toInt());
        item->hasBehavior = true;
    } else if (key == QStringLiteral("collapsed")) {
        item->collapsed = value.toBool();
    } else if (key == QStringLiteral("collapsedTitle")) {
        item->collapsedTitle = value.toString().toStdU16String();
    } else if (key == QStringLiteral("hstretch")) {
        // 2 — «не задано»: у группы растяжение хранится тройкой (0, 1, 2).
        const int code = value.toInt();
        item->hasHorizontalStretch = code != 2;
        item->horizontalStretch = code == 1;
    } else if (key == QStringLiteral("vstretch")) {
        const int code = value.toInt();
        item->hasVerticalStretch = code != 2;
        item->verticalStretch = code == 1;
    } else if (key == QStringLiteral("hspacing")) {
        item->horizontalSpacing = value.toInt() == 0 ? -1 : value.toInt();
    } else if (key == QStringLiteral("vspacing")) {
        item->verticalSpacing = value.toInt() == 0 ? -1 : value.toInt();
    } else if (key == QStringLiteral("halign")) {
        item->horizontalAlign = value.toInt() == 3 ? -1 : value.toInt();
    } else if (key == QStringLiteral("valign")) {
        item->contentVerticalAlign = value.toInt() == 3 ? -1 : value.toInt();
    } else if (key == QStringLiteral("groupHAlign")) {
        item->groupHorizontalAlign = value.toInt() == 3 ? -1 : value.toInt();
    } else if (key == QStringLiteral("groupVAlign")) {
        item->groupVerticalAlign = value.toInt() == 3 ? -1 : value.toInt();
    } else if (key == QStringLiteral("throughAlign")) {
        item->throughAlign = value.toInt() == 2 ? -1 : value.toInt();
    } else if (key == QStringLiteral("showLeftMargin")) {
        item->showLeftMargin = value.toBool() ? 1 : 0;
    } else if (key == QStringLiteral("childItemsWidth")) {
        item->childItemsWidth = value.toInt() == 0 ? -1 : value.toInt();
    } else if (key == QStringLiteral("childrenAlign")) {
        item->childrenAlign = value.toInt();
    } else if (key == QStringLiteral("controlRepresentation")) {
        item->controlRepresentation = value.toBool() ? 1 : 0;
    } else if (key == QStringLiteral("toolTipRepresentation")) {
        item->toolTipRepresentation = value.toInt();
    } else if (key == QStringLiteral("backColor")) {
        item->backColor = value.toString().toStdU16String();
    } else if (key == QStringLiteral("titleTextColor")) {
        item->textColor = value.toString().toStdU16String();
    } else if (key == QStringLiteral("columnsCount")) {
        item->columnsCount = value.toInt();
    } else {
        changed = false;
    }
    if (!changed) {
        return;
    }
    if (objectInspector_ != nullptr) {
        objectInspector_->setDirty(true);
    }
    refreshTreeItem(*item);
    fillPreview();
    if (hint_ != nullptr) {
        hint_->setText(QStringLiteral("Изменено: ") +
                       (item->name.empty() ? QStringLiteral("элемент")
                                           : toQString(item->name)));
    }
    const auto it = widgets_.constFind(reinterpret_cast<quintptr>(item));
    if (it != widgets_.constEnd()) {
        highlightWidget(it.value());
    }
}

void FormView::applyFormInspectorProperty(const QString& key, const QVariant& value) {
    bool changed = true;
    if (key == QStringLiteral("formTitle")) {
        form_.title = value.toString().toStdU16String();
    } else if (key == QStringLiteral("formAutoTitle")) {
        form_.autoTitle = value.toBool();
    } else if (key == QStringLiteral("formCommandBar")) {
        const int location = value.toInt();
        form_.commandBarLocation = location >= 0 && location <= 3 ? location : 1;
    } else if (key == QStringLiteral("formVerticalScroll")) {
        form_.verticalScroll = v8::form::scrollPolicyFromCode(value.toInt());
    } else {
        changed = false;
    }
    if (!changed) {
        return;
    }
    if (objectInspector_ != nullptr) {
        objectInspector_->setDirty(true);
    }
    // Строка «Форма» в дереве показывает собственный заголовок формы, а
    // превью — политику прокрутки: правка видна сразу, до сохранения.
    if (tree_ != nullptr) {
        if (QTreeWidgetItem* root = tree_->topLevelItem(0)) {
            root->setText(0, form_.title.empty() ? QStringLiteral("Форма")
                                                 : toQString(form_.title));
        }
    }
    fillPreview();
    if (hint_ != nullptr) {
        hint_->setText(QStringLiteral("Изменён заголовок формы"));
    }
}

bool FormView::formHeaderChanged() const {
    return form_.title != savedForm_.title || form_.autoTitle != savedForm_.autoTitle ||
           form_.commandBarLocation != savedForm_.commandBarLocation ||
           form_.verticalScroll != savedForm_.verticalScroll;
}

bool FormView::saveInspectorToXml() {
    if (selectedItem_ == nullptr || elementName_.isEmpty()) {
        return false;
    }
    v8::form::Item& item = *selectedItem_;
    v8::form::FormItemEdit edit;
    edit.id = item.id;
    edit.name = item.name;
    edit.title = item.title;
    edit.tooltip = item.tooltip;
    edit.updateTitle = true;
    edit.updateTooltip = true;
    edit.updateVisible = true;
    edit.visible = item.visible;
    edit.updateWidth = true;
    edit.width = item.widthUnits > 0 ? item.widthUnits : -1;
    edit.updateHeight = true;
    edit.height = item.heightUnits > 0 ? item.heightUnits : -1;
    if (item.type == v8::form::ItemType::Field) {
        edit.updateEnabled = true;
        edit.enabled = item.enabled;
        edit.updateReadOnly = true;
        edit.readOnly = item.readOnly;
        edit.updateMultiLine = true;
        edit.multiLine = item.multiLine;
        edit.updateTitleLocation = true;
        edit.titleLocation = static_cast<int>(item.titleLocation);
    }
    if (item.type == v8::form::ItemType::Group) {
        edit.updateShowTitle = true;
        edit.showTitle = item.showTitle;
        edit.updateOrientation = true;
        switch (item.groupMode >= 0 ? item.groupMode : item.orientation) {
        case 2:
            edit.orientation = u"AlwaysHorizontal";
            break;
        case 3:
            edit.orientation = u"HorizontalIfPossible";
            break;
        case 1:
            edit.orientation = u"Horizontal";
            break;
        default:
            edit.orientation = u"Vertical";
            break;
        }
        edit.updateRepresentation = true;
        switch (item.representation) {
        case v8::form::GroupRepresentation::Strong:
            edit.representation = u"StrongSeparation";
            break;
        case v8::form::GroupRepresentation::Weak:
            edit.representation = u"WeakSeparation";
            break;
        case v8::form::GroupRepresentation::Normal:
            edit.representation = u"NormalSeparation";
            break;
        default:
            edit.representation = u"None";
            break;
        }
        edit.updateBehavior = true;
        switch (item.behavior) {
        case v8::form::GroupBehavior::Collapsible:
            edit.behavior = u"Collapsible";
            break;
        case v8::form::GroupBehavior::PopUp:
            edit.behavior = u"PopUp";
            break;
        default:
            edit.behavior = u"Usual";
            break;
        }
        edit.updateCollapsed = true;
        edit.collapsed = item.collapsed;
        // Свойства записи группы (ADR-0185): в XML они пишутся теми же словами,
        // но только у обычной группы — у страницы и группы кнопок запись иная.
        if (item.groupKind == 5) {
        edit.updateCollapsedTitle = true;
        edit.collapsedTitle = item.collapsedTitle;
        edit.updateStretch = true;
        edit.horizontalStretch =
            item.hasHorizontalStretch ? (item.horizontalStretch ? 1 : 0) : -1;
        edit.verticalStretch = item.hasVerticalStretch ? (item.verticalStretch ? 1 : 0) : -1;
        edit.updateHorizontalSpacing = true;
        edit.horizontalSpacing = item.horizontalSpacing < 0 ? 0 : item.horizontalSpacing;
        edit.updateVerticalSpacing = true;
        edit.verticalSpacing = item.verticalSpacing < 0 ? 0 : item.verticalSpacing;
        edit.updateContentHorizontalAlign = true;
        edit.contentHorizontalAlign = item.horizontalAlign;
        edit.updateContentVerticalAlign = true;
        edit.contentVerticalAlign = item.contentVerticalAlign;
        edit.updateGroupHorizontalAlign = true;
        edit.groupHorizontalAlign = groupAlignText(item.groupHorizontalAlign, false);
        edit.updateGroupVerticalAlign = true;
        edit.groupVerticalAlign = groupAlignText(item.groupVerticalAlign, true);
        edit.updateThroughAlign = true;
        edit.throughAlign = item.throughAlign < 0 ? 2 : item.throughAlign;
        edit.updateShowLeftMargin = true;
        edit.showLeftMargin = item.showLeftMargin != 0;
        edit.updateChildItemsWidth = true;
        edit.childItemsWidth = item.childItemsWidth < 0 ? 0 : item.childItemsWidth;
        edit.updateChildrenAlign = true;
        edit.childrenAlign = item.childrenAlign < 0 ? 1 : item.childrenAlign;
        edit.updateControlRepresentation = true;
        edit.controlRepresentation = item.controlRepresentation == 1 ? 1 : 0;
        edit.updateToolTipRepresentation = true;
        edit.toolTipRepresentation =
            item.toolTipRepresentation < 0 ? 0 : item.toolTipRepresentation;
        edit.updateBackColor = true;
        edit.backColor = item.backColor;
        edit.updateTitleTextColor = true;
        edit.titleTextColor = item.textColor;
        }
    }

    // Обработчики событий: набор заменяется целиком, чтобы модель и запись не
    // расходились (снятое в панели событие исчезает из `<Events>`).  Набор с
    // неизмеренным событием не пишется вовсе — писатель отклонил бы правку, —
    // и неизменённый набор тоже: сохранение заголовка не трогает события.
    const std::u16string eventTag = v8::form::itemEventTag(item);
    if (!eventTag.empty() && v8::form::itemEventsMeasured(item) &&
        selectedEventsChanged()) {
        edit.updateEvents = true;
        edit.clearEvents = true;
        edit.events = item.events;
        edit.createHandlers = true;
    }

#if defined(_WIN32)
    const std::filesystem::path path(elementName_.toStdWString());
#else
    const std::filesystem::path path = std::filesystem::u8path(elementName_.toStdString());
#endif
    v8::form::FormSaveResult result;
    if (!v8::form::saveFormItemProperties(path, edit, &result)) {
        QMessageBox::warning(
            this, QStringLiteral("Сохранение XML"),
            QStringLiteral("Не удалось сохранить Form.xml:\n%1")
                .arg(QString::fromStdString(result.error)));
        return false;
    }

    const QString name = toQString(item.name);
    const bool reloaded = reloadFromXml(name);
    if (objectInspector_ != nullptr) {
        objectInspector_->setDirty(false);
    }
    const QString backup = result.backup.empty()
                               ? QString()
                               : QFileInfo(QString::fromStdString(result.backup)).fileName();
    hint_->setText(QStringLiteral("Сохранено в Form.xml") +
                   (backup.isEmpty() ? QString() : QStringLiteral(" · резервная копия ") + backup) +
                   (reloaded ? QString() : QStringLiteral(" · форма перечитана не полностью")));
    return true;
}

bool FormView::saveSelectedFormItem() {
    const HistoryGuard history(this);
    if (formSelected_) {
        // Строка «Форма»: сохранение пишет свойства заголовка и события
        // самой формы — только то, что изменилось (ADR-0197).
        return saveFormSettingsToSource();
    }
    const bool xmlSource =
        elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive);
    if (!xmlSource) {
        if (saveItemHandler_ == nullptr || selectedItem_ == nullptr) {
            QMessageBox::warning(this, QStringLiteral("Сохранение формы"),
                                 QStringLiteral("Для этой формы сохранение свойств не настроено."));
            return false;
        }
        const v8::form::Item item = *selectedItem_;
        const bool eventsChanged = selectedEventsChanged();
        QString error;
        if (!saveItemHandler_(item, eventsChanged, &error)) {
            QMessageBox::warning(this, QStringLiteral("Сохранение формы"), error);
            return false;
        }
        // Сохранённое состояние становится «прочитанным»: повторное нажатие
        // «Сохранить» без правок не переписывает записи событий (ADR-0195).
        savedForm_ = form_;
        if (objectInspector_ != nullptr) {
            objectInspector_->setDirty(false);
        }
        if (hint_ != nullptr) {
            hint_->setText(externalEditing_ ? QStringLiteral("Свойства сохранены в файл")
                                            : QStringLiteral("Свойства сохранены в базу"));
        }
        return true;
    }
    return saveInspectorToXml();
}

bool FormView::saveFormSettingsToSource() {
    const bool xmlSource =
        elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive);
    // Что изменилось: заголовок и набор событий пишутся независимо, и
    // неизменённое не переписывается (ADR-0195, ADR-0197).
    const bool headerChanged = formHeaderChanged();
    const bool eventsChanged = selectedEventsChanged();
    if (!headerChanged && !eventsChanged) {
        if (hint_ != nullptr) {
            hint_->setText(
                QStringLiteral("Свойства формы не изменились — записывать нечего"));
        }
        return true;
    }
    // Набор с неизмеренным событием писатель отклонил бы целиком (ADR-0191),
    // поэтому проверка стоит до записи.
    if (eventsChanged && !v8::form::formEventsMeasured(form_)) {
        QMessageBox::warning(this, QStringLiteral("События формы"),
                             QStringLiteral("В наборе формы есть событие без измеренного "
                                            "GUID-а — запись отменена."));
        return false;
    }

    v8::form::FormHeaderEdit header;
    if (headerChanged) {
        header.updateTitle = true;
        header.title = form_.title;
        header.updateAutoTitle = true;
        header.autoTitle = form_.autoTitle;
        header.updateCommandBarLocation = true;
        header.commandBarLocation = form_.commandBarLocation;
        header.updateVerticalScroll = true;
        header.verticalScroll = form_.verticalScroll;
    }
    const std::vector<v8::form::EventBinding> noEvents;

    if (xmlSource) {
#if defined(_WIN32)
        const std::filesystem::path path(elementName_.toStdWString());
#else
        const std::filesystem::path path = std::filesystem::u8path(elementName_.toStdString());
#endif
        v8::form::FormSaveResult result;
        // Один проход по Form.xml: заголовок и события пишутся одной резервной
        // копией, остальной XML не меняется (ADR-0197).
        if (!v8::form::saveFormSettings(path, header,
                                        eventsChanged ? form_.events : noEvents, {},
                                        eventsChanged, &result, eventsChanged)) {
            QMessageBox::warning(
                this, QStringLiteral("Сохранение XML"),
                QStringLiteral("Не удалось записать свойства формы в Form.xml:\n%1")
                    .arg(QString::fromStdString(result.error)));
            return false;
        }
        const QString backup = result.backup.empty()
                                   ? QString()
                                   : QFileInfo(QString::fromStdString(result.backup)).fileName();
        // Перечитывание возвращает выделение на строку формы: панель
        // показывает записанные значения, а не модель до правки.
        reloadFromXml();
        selectForm();
        if (objectInspector_ != nullptr) {
            objectInspector_->setDirty(false);
        }
        QString note;
        if (headerChanged && eventsChanged) {
            note = QStringLiteral("Заголовок и события формы сохранены в Form.xml");
        } else if (headerChanged) {
            note = QStringLiteral("Заголовок формы сохранён в Form.xml");
        } else {
            note = QStringLiteral("События формы сохранены в Form.xml");
        }
        if (!backup.isEmpty()) {
            note += QStringLiteral(" · резервная копия ") + backup;
        }
        if (!result.handlersCreated.empty()) {
            note += QStringLiteral(" · заготовок процедур: ") +
                    QString::number(static_cast<int>(result.handlersCreated.size()));
        }
        hint_->setText(note);
        return true;
    }

    if (saveFormSettingsHandler_ == nullptr) {
        QMessageBox::warning(this, QStringLiteral("Сохранение формы"),
                             QStringLiteral("Для этой формы сохранение свойств "
                                            "не настроено."));
        return false;
    }
    QString error;
    if (!saveFormSettingsHandler_(form_, headerChanged, eventsChanged, &error)) {
        QMessageBox::warning(this, QStringLiteral("Сохранение формы"), error);
        return false;
    }
    // Обработчик оболочки перечитывает вкладку и снова выбирает строку формы,
    // поэтому записанное уже прочитано и второй раз не пишется (ADR-0196).
    if (objectInspector_ != nullptr) {
        objectInspector_->setDirty(false);
    }
    if (hint_ != nullptr) {
        if (headerChanged && eventsChanged) {
            hint_->setText(externalEditing_
                               ? QStringLiteral("Заголовок и события формы сохранены в файл")
                               : QStringLiteral("Заголовок и события формы сохранены в базу"));
        } else if (headerChanged) {
            hint_->setText(externalEditing_
                               ? QStringLiteral("Заголовок формы сохранён в файл")
                               : QStringLiteral("Заголовок формы сохранён в базу"));
        } else {
            hint_->setText(externalEditing_
                               ? QStringLiteral("События формы сохранены в файл")
                               : QStringLiteral("События формы сохранены в базу"));
        }
    }
    return true;
}

bool FormView::selectedEventsChanged() const {
    const auto differs = [](const std::vector<v8::form::EventBinding>& before,
                            const std::vector<v8::form::EventBinding>& after) {
        if (before.size() != after.size()) {
            return true;
        }
        for (std::size_t i = 0; i < before.size(); ++i) {
            if (!v8::base::equalsIgnoreCase(before[i].name, after[i].name) ||
                before[i].handler != after[i].handler) {
                return true;
            }
        }
        return false;
    };
    if (formSelected_) {
        // События самой формы сравниваются с прочитанной формой так же, как
        // события элемента: неизменённый набор не переписывается (ADR-0196).
        return differs(savedForm_.events, form_.events);
    }
    if (selectedItem_ == nullptr) {
        return false;
    }
    // У элемента без имени искать нечего: сравнить с прочитанной формой можно
    // только по имени, поэтому набор считается изменённым.
    if (selectedItem_->name.empty()) {
        return true;
    }
    const v8::form::Item* saved = findSavedItem(savedForm_.items, selectedItem_->name);
    // Элемента в прочитанной форме нет (его только что создали): набор считается
    // изменённым, иначе обработчик не записался бы вовсе.
    if (saved == nullptr) {
        return true;
    }
    return differs(saved->events, selectedItem_->events);
}

void FormView::revertInspector() {
    const bool xmlSource =
        elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive);
    if (formSelected_) {
        // Отмена для строки «Форма»: выгрузка перечитывается с диска, а у
        // двоичной формы в памяти восстанавливается прочитанный набор (ADR-0196).
        if (xmlSource) {
            reloadFromXml();
        } else {
            form_ = savedForm_;
            fillTree();
            fillPreview();
            fillAttributes();
            fillCommands();
            fillModule();
        }
        selectForm();
        if (objectInspector_ != nullptr) {
            objectInspector_->setDirty(false);
        }
        return;
    }
    const QString name = selectedItem_ != nullptr ? toQString(selectedItem_->name) : QString();
    if (xmlSource) {
        reloadFromXml(name);
        return;
    }
    form_ = savedForm_;
    selectedItem_ = nullptr;
    fillTree();
    fillPreview();
    fillAttributes();
    fillCommands();
    fillModule();
    if (!name.isEmpty()) {
        selectFormItem(name);
    } else {
        updateInspector(nullptr);
    }
    if (objectInspector_ != nullptr) {
        objectInspector_->setDirty(false);
    }
}

bool FormView::reloadFromXml(const QString& selectName) {
    if (elementName_.isEmpty()) {
        return false;
    }
    QFile file(elementName_);
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, QStringLiteral("Форма"),
                             QStringLiteral("Не удалось прочитать Form.xml"));
        return false;
    }
    const QByteArray bytes = file.readAll();
    file.close();
    const QString text = QString::fromUtf8(bytes);
    v8::form::Form form;
    std::u16string error;
    if (!v8::form::parseFormXml(text.toStdU16String(), &form, &error)) {
        QMessageBox::warning(this, QStringLiteral("Форма"),
                             QStringLiteral("Form.xml не разобран после правки:\n%1")
                                 .arg(toQString(error)));
        return false;
    }
    setForm(form, title_, elementName_);
    if (!selectName.isEmpty()) {
        selectFormItem(selectName);
    }
    return true;
}

void FormView::setAddFieldHandler(std::function<void(const QString&)> handler) {
    addFieldHandler_ = std::move(handler);
    updateAddElementUi();
}

void FormView::setAddAttributeHandler(std::function<void()> handler) {
    addAttributeHandler_ = std::move(handler);
    if (addAttributeButton_ != nullptr) {
        addAttributeButton_->setVisible(addAttributeHandler_ != nullptr);
    }
}

void FormView::setAddGroupHandler(std::function<void(const QString&)> handler) {
    addGroupHandler_ = std::move(handler);
    updateAddElementUi();
}

void FormView::setAddButtonHandler(std::function<void(const NewButton&)> handler) {
    addButtonHandler_ = std::move(handler);
    updateAddElementUi();
}

void FormView::setAddDecorationHandler(std::function<void(const NewDecoration&)> handler) {
    addDecorationHandler_ = std::move(handler);
    updateAddElementUi();
}

void FormView::setAddPagesHandler(std::function<void(const NewPages&)> handler) {
    addPagesHandler_ = std::move(handler);
    updateAddElementUi();
}

void FormView::setAddPageHandler(std::function<void(const NewPage&)> handler) {
    addPageHandler_ = std::move(handler);
    updateAddElementUi();
}

void FormView::setRemoveItemHandler(std::function<bool(const QString&, QString*)> handler) {
    removeItemHandler_ = std::move(handler);
}

void FormView::setMoveItemHandler(
    std::function<bool(const QString&, int, QString*)> handler) {
    moveItemHandler_ = std::move(handler);
}

void FormView::setMoveFieldToGroupHandler(
    std::function<bool(const QString&, const QString&, QString*)> handler) {
    moveFieldToGroupHandler_ = std::move(handler);
}

void FormView::setMoveFieldOutOfGroupHandler(
    std::function<bool(const QString&, const QString&, QString*)> handler) {
    moveFieldOutOfGroupHandler_ = std::move(handler);
}

void FormView::setMoveFieldInGroupHandler(
    std::function<bool(const QString&, const QString&, bool, QString*)> handler) {
    moveFieldInGroupHandler_ = std::move(handler);
}

void FormView::setSaveItemHandler(
    std::function<bool(const v8::form::Item&, bool, QString*)> handler) {
    saveItemHandler_ = std::move(handler);
    if (selectedItem_ != nullptr) {
        updateInspector(selectedItem_);
    } else if (formSelected_) {
        updateFormInspector();
    }
}

void FormView::setSaveFormSettingsHandler(
    std::function<bool(const v8::form::Form& form, bool headerChanged,
                       bool eventsChanged, QString*)> handler) {
    saveFormSettingsHandler_ = std::move(handler);
    if (formSelected_) {
        updateFormInspector();
    }
}

void FormView::setEditAttributeHandler(std::function<void(const QString&)> handler) {
    editAttributeHandler_ = std::move(handler);
    updateAttributeButtons();
}

void FormView::setRemoveAttributeHandler(
    std::function<bool(const QString&, QString*)> handler) {
    removeAttributeHandler_ = std::move(handler);
    updateAttributeButtons();
}

void FormView::setUseAlwaysHandler(
    std::function<bool(const QString&, const QString&, bool, QString*)> handler) {
    useAlwaysHandler_ = std::move(handler);
    if (attributes_ != nullptr) {
        fillAttributes();
    }
}

void FormView::setEditCommandHandler(std::function<void(const QString&)> handler) {
    editCommandHandler_ = std::move(handler);
}

void FormView::setAddCommandHandler(std::function<void()> handler) {
    addCommandHandler_ = std::move(handler);
    if (addCommandButton_ != nullptr) {
        addCommandButton_->setVisible(externalEditing_ && addCommandHandler_ != nullptr);
    }
}

void FormView::setRemoveCommandHandler(std::function<bool(const QString&, QString*)> handler) {
    removeCommandHandler_ = std::move(handler);
}

void FormView::setSaveModuleHandler(std::function<bool(const QString&, QString*)> handler) {
    saveModuleHandler_ = std::move(handler);
    if (saveModuleButton_ != nullptr) {
        saveModuleButton_->setEnabled(externalEditing_ && saveModuleHandler_ != nullptr);
    }
}

void FormView::setModuleModifiedHandler(std::function<void(bool)> handler) {
    moduleModifiedHandler_ = std::move(handler);
}

void FormView::setExternalEditing(bool editable) {
    externalEditing_ = editable;
    if (module_ != nullptr) {
        module_->setReadOnly(!editable);
        module_->setPlaceholderText(editable
                                        ? QStringLiteral("Модуль формы пуст — можно писать код.")
                                        : QStringLiteral("Модуль формы пуст."));
    }
    if (saveModuleButton_ != nullptr) {
        saveModuleButton_->setVisible(editable);
        saveModuleButton_->setEnabled(editable && saveModuleHandler_ != nullptr);
    }
    if (moduleHint_ != nullptr) {
        moduleHint_->setVisible(editable);
    }
    if (addCommandButton_ != nullptr) {
        addCommandButton_->setVisible(editable && addCommandHandler_ != nullptr);
    }
    updateAttributeButtons();
    updateAddElementUi();
}

void FormView::setHistoryHandlers(std::function<bool(QByteArray*, QString*)> read,
                                  std::function<bool(const QByteArray&, QString*)> restore) {
    historyRead_ = std::move(read);
    historyRestore_ = std::move(restore);
    historyError_.clear();
    updateHistoryUi();
}

void FormView::setHistoryChangedHandler(std::function<void()> handler) {
    historyChangedHandler_ = std::move(handler);
}

bool FormView::historyAvailable() const {
    const bool callbacks = historyRead_ != nullptr && historyRestore_ != nullptr;
    const bool xmlSource =
        elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive);
    return callbacks || xmlSource;
}

bool FormView::captureHistorySnapshot(QByteArray* bytes) {
    if (bytes == nullptr) {
        return false;
    }
    if (historyRead_ != nullptr) {
        QString error;
        if (!historyRead_(bytes, &error)) {
            historyError_ = error;
            return false;
        }
        return true;
    }
    if (elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive)) {
        QFile file(elementName_);
        if (!file.open(QIODevice::ReadOnly)) {
            historyError_ =
                QStringLiteral("Не удалось прочитать Form.xml: %1").arg(file.errorString());
            return false;
        }
        *bytes = file.readAll();
        return true;
    }
    return false;
}

bool FormView::restoreHistorySnapshot(const QByteArray& bytes, QString* error) {
    if (historyRestore_ != nullptr) {
        QString local;
        if (!historyRestore_(bytes, &local)) {
            if (error != nullptr) {
                *error = local.isEmpty() ? QStringLiteral("Не удалось восстановить источник формы.")
                                         : local;
            }
            return false;
        }
        return true;
    }
    if (!elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive)) {
        if (error != nullptr) {
            *error = QStringLiteral("Для этого источника отмена не настроена.");
        }
        return false;
    }
    QSaveFile file(elementName_);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось открыть Form.xml для записи: %1")
                         .arg(file.errorString());
        }
        return false;
    }
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось восстановить Form.xml: %1")
                         .arg(file.errorString());
        }
        return false;
    }
    // reloadFromXml перечитывает модель, дерево и превью; если XML не
    // разобрался, отмена не считается состоявшейся, хотя файл уже восстановлен.
    if (!reloadFromXml()) {
        if (error != nullptr) {
            *error = QStringLiteral("Form.xml восстановлен, но не разобран заново.");
        }
        return false;
    }
    return true;
}

void FormView::pushHistoryState(const QByteArray& before) {
    constexpr std::size_t kHistoryLimit = 32;
    undoHistory_.push_back(before);
    if (undoHistory_.size() > kHistoryLimit) {
        undoHistory_.erase(undoHistory_.begin());
    }
    redoHistory_.clear();
    historyError_.clear();
    updateHistoryUi();
}

void FormView::updateHistoryUi() {
    if (historyChangedHandler_ != nullptr) {
        historyChangedHandler_();
    }
}

bool FormView::canUndo() const {
    return !undoHistory_.empty();
}

bool FormView::canRedo() const {
    return !redoHistory_.empty();
}

bool FormView::isModuleTabCurrent() const {
    return tabs_ != nullptr && modulePage_ != nullptr &&
           tabs_->currentWidget() == modulePage_;
}

bool FormView::undo() {
    if (undoHistory_.empty()) {
        return false;
    }
    QByteArray current;
    if (!captureHistorySnapshot(&current)) {
        updateHistoryUi();
        return false;
    }
    const QByteArray target = undoHistory_.back();
    QString error;
    if (!restoreHistorySnapshot(target, &error)) {
        historyError_ = error;
        updateHistoryUi();
        return false;
    }
    undoHistory_.pop_back();
    redoHistory_.push_back(current);
    historyError_.clear();
    updateHistoryUi();
    if (hint_ != nullptr) {
        hint_->setText(QStringLiteral("Правка формы отменена"));
    }
    return true;
}

bool FormView::redo() {
    if (redoHistory_.empty()) {
        return false;
    }
    QByteArray current;
    if (!captureHistorySnapshot(&current)) {
        updateHistoryUi();
        return false;
    }
    const QByteArray target = redoHistory_.back();
    QString error;
    if (!restoreHistorySnapshot(target, &error)) {
        historyError_ = error;
        updateHistoryUi();
        return false;
    }
    redoHistory_.pop_back();
    undoHistory_.push_back(current);
    historyError_.clear();
    updateHistoryUi();
    if (hint_ != nullptr) {
        hint_->setText(QStringLiteral("Правка формы повторена"));
    }
    return true;
}

void FormView::clearHistory() {
    undoHistory_.clear();
    redoHistory_.clear();
    historyError_.clear();
    updateHistoryUi();
}

QString FormView::selectedItemName() const {
    return selectedItem_ != nullptr ? toQString(selectedItem_->name) : QString();
}

QString FormView::moduleEditorText() const {
    return module_ != nullptr ? module_->toPlainText() : QString();
}

bool FormView::isModuleModified() const {
    return module_ != nullptr && module_->document() != nullptr &&
           module_->document()->isModified();
}

void FormView::updateModuleDirtyUi(bool dirty) {
    const bool external = externalEditing_;
    if (external && dirty && !fillingModule_ &&
        (!undoHistory_.empty() || !redoHistory_.empty())) {
        // Снимки файла до появления несохранённого текста модуля больше не
        // соответствуют редактору; безопаснее начать историю формы заново.
        clearHistory();
    }
    if (tabs_ != nullptr && modulePage_ != nullptr) {
        const int index = tabs_->indexOf(modulePage_);
        if (index >= 0) {
            tabs_->setTabText(index, dirty ? QStringLiteral("Модуль *") : QStringLiteral("Модуль"));
        }
    }
    if (saveModuleButton_ != nullptr) {
        saveModuleButton_->setEnabled(external && saveModuleHandler_ != nullptr);
    }
    if (moduleModifiedHandler_ != nullptr) {
        moduleModifiedHandler_(dirty);
    }
}

bool FormView::saveModuleEditor() {
    // Сам модуль уже изменён в редакторе; сохраняем его, а не снимаем ещё раз
    // автосохранением перед снимком.
    const HistoryGuard history(this, false);
    if (!externalEditing_ || module_ == nullptr) {
        return false;
    }
    if (saveModuleHandler_ == nullptr) {
        QMessageBox::warning(this, QStringLiteral("Сохранение модуля"),
                             QStringLiteral("Для этой формы сохранение модуля не настроено."));
        return false;
    }
    const QString text = module_->toPlainText();
    QString error;
    if (!saveModuleHandler_(text, &error)) {
        if (error.isEmpty()) {
            error = QStringLiteral("Не удалось сохранить модуль формы.");
        }
        if (hint_ != nullptr) {
            hint_->setText(QStringLiteral("Модуль не сохранён"));
        }
        QMessageBox::warning(this, QStringLiteral("Сохранение модуля"), error);
        return false;
    }
    // Обработчик оболочки перечитывает форму, поэтому текст уже прочитан из
    // файла; снимаем пометку правки, чтобы вкладка и Ctrl+S не считали его
    // несохранённым.
    if (module_->document() != nullptr) {
        module_->document()->setModified(false);
    }
    if (hint_ != nullptr) {
        hint_->setText(QStringLiteral("Модуль формы сохранён в файл"));
    }
    return true;
}

QString FormView::selectedAttributeName() const {
    if (attributes_ == nullptr) {
        return {};
    }
    const QTreeWidgetItem* item = attributes_->currentItem();
    return item != nullptr ? item->data(0, Qt::UserRole).toString() : QString();
}

bool FormView::selectedAttributeIsMain() const {
    if (attributes_ == nullptr) {
        return false;
    }
    const QTreeWidgetItem* item = attributes_->currentItem();
    return item != nullptr && item->data(0, Qt::UserRole + 1).toBool();
}

bool FormView::selectedAttributeIsColumn() const {
    if (attributes_ == nullptr) {
        return false;
    }
    const QTreeWidgetItem* item = attributes_->currentItem();
    return item != nullptr && item->parent() != nullptr;
}

void FormView::applyAttributeUseAlways(const QString& attribute, const QString& column,
                                       bool useAlways) {
    if (useAlwaysHandler_ == nullptr) {
        return;
    }
    const HistoryGuard history(this);
    QString error;
    if (!useAlwaysHandler_(attribute, column, useAlways, &error)) {
        if (!error.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("Использовать всегда"), error);
        }
        fillAttributes();
    }
}

void FormView::updateAttributeButtons() {
    const QString name = selectedAttributeName();
    const bool column = selectedAttributeIsColumn();
    if (editAttributeButton_ != nullptr) {
        const bool show = externalEditing_ && editAttributeHandler_ != nullptr;
        editAttributeButton_->setVisible(show);
        editAttributeButton_->setEnabled(show && !name.isEmpty() && !column);
    }
    if (removeAttributeButton_ != nullptr) {
        const bool show = externalEditing_ && removeAttributeHandler_ != nullptr;
        removeAttributeButton_->setVisible(show);
        removeAttributeButton_->setEnabled(show && !name.isEmpty() &&
                                           !selectedAttributeIsMain() && !column);
    }
}

void FormView::editSelectedAttribute() {
    if (selectedAttributeIsColumn()) {
        return;
    }
    const HistoryGuard history(this);
    const QString name = selectedAttributeName();
    if (!name.isEmpty() && editAttributeHandler_ != nullptr) {
        editAttributeHandler_(name);
    }
}

void FormView::removeSelectedAttribute() {
    if (selectedAttributeIsColumn()) {
        return;
    }
    const HistoryGuard history(this);
    const QString name = selectedAttributeName();
    if (name.isEmpty() || removeAttributeHandler_ == nullptr) {
        return;
    }
    QString error;
    if (!removeAttributeHandler_(name, &error) && !error.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Удалить реквизит"), error);
    }
}

void FormView::showAttributesMenu(const QPoint& position) {
    if (!externalEditing_ || attributes_ == nullptr) {
        return;
    }
    QTreeWidgetItem* clicked = attributes_->itemAt(position);
    if (clicked != nullptr) {
        attributes_->setCurrentItem(clicked);
    }
    const QString name = selectedAttributeName();
    const bool column = selectedAttributeIsColumn();
    QMenu menu(this);
    QAction* edit = menu.addAction(QStringLiteral("Изменить реквизит…"));
    edit->setEnabled(editAttributeHandler_ != nullptr && !name.isEmpty() && !column);
    connect(edit, &QAction::triggered, this, [this] { editSelectedAttribute(); });
    QAction* remove = menu.addAction(QStringLiteral("Удалить реквизит…"));
    remove->setEnabled(removeAttributeHandler_ != nullptr && !name.isEmpty() &&
                       !selectedAttributeIsMain() && !column);
    connect(remove, &QAction::triggered, this, [this] { removeSelectedAttribute(); });
    menu.exec(attributes_->viewport()->mapToGlobal(position));
}

QString FormView::selectedCommandName() const {
    if (commands_ == nullptr) {
        return {};
    }
    const int row = commands_->currentRow();
    if (row < 0) {
        return {};
    }
    const QTableWidgetItem* item = commands_->item(row, 0);
    return item != nullptr ? item->data(Qt::UserRole).toString() : QString();
}

void FormView::editCommand(const QString& name) {
    const HistoryGuard history(this);
    if (!name.isEmpty() && editCommandHandler_ != nullptr) {
        editCommandHandler_(name);
    }
}

void FormView::removeCommand(const QString& name) {
    const HistoryGuard history(this);
    if (name.isEmpty() || removeCommandHandler_ == nullptr) {
        return;
    }
    QString error;
    if (!removeCommandHandler_(name, &error) && !error.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Удалить команду"), error);
    }
}

void FormView::showCommandsMenu(const QPoint& position) {
    if (!externalEditing_ || commands_ == nullptr) {
        return;
    }
    QTableWidgetItem* clicked = commands_->itemAt(position);
    if (clicked != nullptr) {
        commands_->selectRow(clicked->row());
    }
    const QString name = selectedCommandName();
    QMenu menu(this);
    QAction* add = menu.addAction(QStringLiteral("Добавить команду…"));
    add->setEnabled(addCommandHandler_ != nullptr);
    connect(add, &QAction::triggered, this, [this] {
        if (addCommandHandler_ != nullptr) {
            const HistoryGuard history(this);
            addCommandHandler_();
        }
    });
    menu.addSeparator();
    QAction* edit = menu.addAction(QStringLiteral("Свойства команды…"));
    edit->setEnabled(editCommandHandler_ != nullptr && !name.isEmpty());
    connect(edit, &QAction::triggered, this, [this, name] { editCommand(name); });
    QAction* remove = menu.addAction(QStringLiteral("Удалить команду…"));
    remove->setEnabled(removeCommandHandler_ != nullptr && !name.isEmpty());
    connect(remove, &QAction::triggered, this, [this, name] { removeCommand(name); });
    menu.exec(commands_->viewport()->mapToGlobal(position));
}

void FormView::refreshInspector() {
    if (formSelected_) {
        updateFormInspector();
    } else if (selectedItem_ != nullptr) {
        updateInspector(selectedItem_);
    } else if (objectInspector_ != nullptr) {
        objectInspector_->clearObject();
    }
}

void FormView::applyExternalInspectorProperty(const QString& key, const QVariant& value) {
    applyInspectorProperty(key, value);
}

void FormView::applyExternalInspectorEvent(const QString& name, const QString& handler) {
    applyEventHandler(name, handler);
}

bool FormView::saveExternalInspector() {
    return saveSelectedFormItem();
}

void FormView::revertExternalInspector() {
    revertInspector();
}

void FormView::addFieldToForm() {
    const HistoryGuard history(this);
    if (addFieldHandler_ != nullptr && selectedItem_ != nullptr &&
        selectedItem_->type == v8::form::ItemType::Group) {
        addFieldHandler_(toQString(selectedItem_->name));
        return;
    }
    if (selectedItem_ == nullptr ||
        selectedItem_->type != v8::form::ItemType::Group ||
        selectedItem_->id.empty()) {
        QMessageBox::information(
            this, QStringLiteral("Новое поле"),
            QStringLiteral("Выберите группу или страницу, в которую добавить поле."));
        return;
    }
    FormFieldDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const QString name = dialog.fieldName();
    if (name.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Новое поле"),
                             QStringLiteral("Укажите имя поля."));
        return;
    }

    v8::form::FormItemCreate create;
    create.parentId = selectedItem_->id;
    create.name = name.toStdU16String();
    create.title = dialog.fieldTitle().toStdU16String();
    create.dataPath = dialog.dataPath().toStdU16String();
    v8::form::FormSaveResult result;
#if defined(_WIN32)
    const std::filesystem::path path(elementName_.toStdWString());
#else
    const std::filesystem::path path = std::filesystem::u8path(elementName_.toStdString());
#endif
    if (!v8::form::addInputField(path, create, &result)) {
        QMessageBox::warning(
            this, QStringLiteral("Новое поле"),
            QStringLiteral("Не удалось добавить поле:\n%1")
                .arg(QString::fromStdString(result.error)));
        return;
    }
    reloadFromXml(name);
    hint_->setText(QStringLiteral("Поле добавлено в Form.xml") +
                   (result.backup.empty()
                        ? QString()
                        : QStringLiteral(" · резервная копия ") +
                              QFileInfo(QString::fromStdString(result.backup)).fileName()));
}

void FormView::addGroupToForm() {
    const HistoryGuard history(this);
    // Форма из базы: группа пишется в бинарный payload, как поле (ADR-0067).
    if (addGroupHandler_ != nullptr && selectedItem_ != nullptr &&
        selectedItem_->type == v8::form::ItemType::Group) {
        addGroupHandler_(toQString(selectedItem_->name));
        return;
    }
    if (selectedItem_ == nullptr ||
        selectedItem_->type != v8::form::ItemType::Group ||
        selectedItem_->id.empty()) {
        QMessageBox::information(
            this, QStringLiteral("Новая группа"),
            QStringLiteral("Выберите группу или страницу, в которую добавить группу."));
        return;
    }
    FormGroupDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const QString name = dialog.groupName();
    if (name.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Новая группа"),
                             QStringLiteral("Укажите имя группы."));
        return;
    }

    v8::form::FormGroupCreate create;
    create.parentId = selectedItem_->id;
    create.name = name.toStdU16String();
    create.title = dialog.groupTitle().toStdU16String();
    create.horizontal = dialog.horizontal();
    v8::form::FormSaveResult result;
#if defined(_WIN32)
    const std::filesystem::path path(elementName_.toStdWString());
#else
    const std::filesystem::path path = std::filesystem::u8path(elementName_.toStdString());
#endif
    if (!v8::form::addUsualGroup(path, create, &result)) {
        QMessageBox::warning(
            this, QStringLiteral("Новая группа"),
            QStringLiteral("Не удалось добавить группу:\n%1")
                .arg(QString::fromStdString(result.error)));
        return;
    }
    reloadFromXml(name);
    hint_->setText(QStringLiteral("Группа добавлена в Form.xml") +
                   (result.backup.empty()
                        ? QString()
                        : QStringLiteral(" · резервная копия ") +
                              QFileInfo(QString::fromStdString(result.backup)).fileName()));
}

void FormView::addButtonToForm() {
    const HistoryGuard history(this);
    const bool canAdd = selectedItem_ != nullptr &&
                        (selectedItem_->type == v8::form::ItemType::Group ||
                         selectedItem_->type == v8::form::ItemType::AutoCommandBar) &&
                        (addButtonHandler_ != nullptr || !selectedItem_->id.empty());
    if (!canAdd) {
        QMessageBox::information(
            this, QStringLiteral("Новая кнопка"),
            QStringLiteral("Выберите группу, страницу или командную панель, "                           "в которую добавить кнопку."));
        return;
    }
    // Форма из базы: кнопка живёт вместе с собственной командой формы, и
    // диалог спрашивает команду и обработчик (ADR-0177).
    if (addButtonHandler_ != nullptr) {
        FormButtonDialog dialog(this, /*customCommand=*/true);
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }
        const QString name = dialog.buttonName();
        if (name.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("Новая кнопка"),
                                 QStringLiteral("Укажите имя кнопки."));
            return;
        }
        NewButton request;
        request.name = name;
        request.title = dialog.buttonTitle();
        request.command = dialog.customCommandName();
        request.action = dialog.actionName();
        // Выбранная группа или страница — контейнер кнопки; командная панель
        // формы означает обычное место кнопки (ADR-0180).
        if (selectedItem_->type == v8::form::ItemType::Group) {
            request.container = toQString(selectedItem_->name);
        }
        addButtonHandler_(request);
        return;
    }
    FormButtonDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const QString name = dialog.buttonName();
    if (name.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Новая кнопка"),
                             QStringLiteral("Укажите имя кнопки."));
        return;
    }

    v8::form::FormButtonCreate create;
    create.parentId = selectedItem_->id;
    create.name = name.toStdU16String();
    create.title = dialog.buttonTitle().toStdU16String();
    create.commandName = dialog.commandName().toStdU16String();
    create.defaultButton = dialog.defaultButton();
    v8::form::FormSaveResult result;
#if defined(_WIN32)
    const std::filesystem::path path(elementName_.toStdWString());
#else
    const std::filesystem::path path = std::filesystem::u8path(elementName_.toStdString());
#endif
    if (!v8::form::addUsualButton(path, create, &result)) {
        QMessageBox::warning(
            this, QStringLiteral("Новая кнопка"),
            QStringLiteral("Не удалось добавить кнопку:\n%1")
                .arg(QString::fromStdString(result.error)));
        return;
    }
    reloadFromXml(name);
    hint_->setText(QStringLiteral("Кнопка добавлена в Form.xml") +
                   (result.backup.empty()
                        ? QString()
                        : QStringLiteral(" · резервная копия ") +
                              QFileInfo(QString::fromStdString(result.backup)).fileName()));
}

void FormView::addDecorationToForm() {
    const HistoryGuard history(this);
    // Надпись есть только в форме из базы: у XML-выгрузки нет ни писателя
    // декораций, ни замеренной записи (ADR-0179).
    if (addDecorationHandler_ == nullptr) {
        return;
    }
    FormDecorationDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const QString name = dialog.decorationName();
    if (name.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Новая надпись"),
                             QStringLiteral("Укажите имя надписи."));
        return;
    }
    NewDecoration request;
    request.name = name;
    request.title = dialog.decorationTitle();
    // Выбранная группа (или страница) — контейнер надписи; любой другой
    // элемент оставляет надпись на верхнем уровне формы.
    if (selectedItem_ != nullptr && selectedItem_->type == v8::form::ItemType::Group) {
        request.container = toQString(selectedItem_->name);
    }
    addDecorationHandler_(request);
}

void FormView::addPagesToForm() {
    const HistoryGuard history(this);
    // Группа страниц пишется только в форму из базы: у XML-выгрузки нет ни
    // писателя, ни замеренной записи (ADR-0180).
    if (addPagesHandler_ == nullptr) {
        return;
    }
    FormPagesDialog dialog(FormPagesDialog::Mode::Pages, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const QString name = dialog.itemName();
    if (name.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Новые страницы"),
                             QStringLiteral("Укажите имя группы страниц."));
        return;
    }
    NewPages request;
    request.name = name;
    request.title = dialog.itemTitle();
    // Обычная группа или страница принимают страницы внутрь себя, любой
    // другой элемент оставляет их на верхнем уровне формы.
    if (selectedItem_ != nullptr && selectedItem_->type == v8::form::ItemType::Group &&
        (selectedItem_->groupKind == 4 || selectedItem_->groupKind == 5)) {
        request.container = toQString(selectedItem_->name);
    }
    addPagesHandler_(request);
}

void FormView::addPageToForm() {
    const HistoryGuard history(this);
    if (addPageHandler_ == nullptr) {
        return;
    }
    if (selectedItem_ == nullptr || selectedItem_->type != v8::form::ItemType::Group ||
        selectedItem_->groupKind != 3) {
        QMessageBox::information(
            this, QStringLiteral("Новая страница"),
            QStringLiteral("Выберите группу страниц, в которую добавить страницу."));
        return;
    }
    FormPagesDialog dialog(FormPagesDialog::Mode::Page, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const QString name = dialog.itemName();
    if (name.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Новая страница"),
                             QStringLiteral("Укажите имя страницы."));
        return;
    }
    NewPage request;
    request.name = name;
    request.title = dialog.itemTitle();
    request.pages = toQString(selectedItem_->name);
    addPageHandler_(request);
}

QString FormView::elementKindLabel(ElementKind kind) {
    switch (kind) {
    case ElementKind::Field:
        return QStringLiteral("Поле ввода");
    case ElementKind::UsualGroup:
        return QStringLiteral("Обычная группа");
    case ElementKind::Button:
        return QStringLiteral("Кнопка");
    case ElementKind::Decoration:
        return QStringLiteral("Надпись");
    case ElementKind::Pages:
        return QStringLiteral("Группа страниц");
    case ElementKind::Page:
        return QStringLiteral("Страница");
    }
    return QString();
}

bool FormView::canAddElement(ElementKind kind) const {
    const bool xmlSource =
        elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive);
    const bool group = selectedItem_ != nullptr &&
                       selectedItem_->type == v8::form::ItemType::Group;
    const bool commandBar = selectedItem_ != nullptr &&
                            selectedItem_->type == v8::form::ItemType::AutoCommandBar;
    switch (kind) {
    case ElementKind::Field:
        return group && (xmlSource || addFieldHandler_ != nullptr);
    case ElementKind::UsualGroup:
        return group && (xmlSource || addGroupHandler_ != nullptr);
    case ElementKind::Button:
        return (group || commandBar) && (xmlSource || addButtonHandler_ != nullptr);
    case ElementKind::Decoration:
        return !xmlSource && addDecorationHandler_ != nullptr;
    case ElementKind::Pages:
        return !xmlSource && addPagesHandler_ != nullptr;
    case ElementKind::Page:
        return group && selectedItem_->groupKind == 3 && !xmlSource &&
               addPageHandler_ != nullptr;
    }
    return false;
}

QList<FormView::ElementKind> FormView::availableElementKinds() const {
    const QList<ElementKind> all = {ElementKind::Field, ElementKind::UsualGroup,
                                    ElementKind::Button, ElementKind::Decoration,
                                    ElementKind::Pages, ElementKind::Page};
    QList<ElementKind> result;
    for (ElementKind kind : all) {
        if (canAddElement(kind)) {
            result.append(kind);
        }
    }
    return result;
}

bool FormView::addElementOfKind(ElementKind kind) {
    if (!canAddElement(kind)) {
        return false;
    }
    switch (kind) {
    case ElementKind::Field:
        addFieldToForm();
        return true;
    case ElementKind::UsualGroup:
        addGroupToForm();
        return true;
    case ElementKind::Button:
        addButtonToForm();
        return true;
    case ElementKind::Decoration:
        addDecorationToForm();
        return true;
    case ElementKind::Pages:
        addPagesToForm();
        return true;
    case ElementKind::Page:
        addPageToForm();
        return true;
    }
    return false;
}

void FormView::openAddElementPicker() {
    const QList<ElementKind> kinds = availableElementKinds();
    if (kinds.isEmpty()) {
        hint_->setText(QStringLiteral(
            "Выберите группу, страницу или командную панель — вид элемента зависит от места."));
        return;
    }
    FormElementPickerDialog dialog(kinds, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    ElementKind kind = ElementKind::Field;
    if (dialog.selectedKind(&kind)) {
        addElementOfKind(kind);
    }
}

void FormView::updateAddElementUi() {
    if (addElementButton_ == nullptr) {
        return;
    }
    const bool xmlSource =
        elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive);
    const bool hasWriter = addFieldHandler_ != nullptr || addGroupHandler_ != nullptr ||
                           addButtonHandler_ != nullptr ||
                           addDecorationHandler_ != nullptr ||
                           addPagesHandler_ != nullptr || addPageHandler_ != nullptr;
    const QList<ElementKind> kinds = availableElementKinds();
    addElementButton_->setVisible(xmlSource || hasWriter);
    addElementButton_->setEnabled(!kinds.isEmpty());
    addElementButton_->setToolTip(
        kinds.isEmpty()
            ? QStringLiteral("Выберите группу или страницу, чтобы добавить элемент")
            : QStringLiteral("Доступно видов элементов: %1").arg(kinds.size()));
}

void FormView::removeSelectedItem() {
    const HistoryGuard history(this);
    if (selectedItem_ == nullptr) {
        return;
    }
    const QString name = toQString(selectedItem_->name);
    // Контейнер уносит с собой всё поддерево: запись группы хранит детей
    // внутри себя, и подтверждение называет их число, а не «удалить группу?».
    const int nested = descendantCount(*selectedItem_);
    const QString nestedNote =
        nested == 0 ? QString()
                    : QStringLiteral("\nВместе с ним будут удалены вложенные элементы: %1.")
                          .arg(nested);
    // Форма из базы: писатель находит элемент по имени, поэтому безымянный
    // элемент (служебная подсказка, декор без имени) не удаляется.
    if (removeItemHandler_ != nullptr) {
        if (name.isEmpty()) {
            QMessageBox::information(
                this, QStringLiteral("Удалить элемент"),
                QStringLiteral("У элемента нет имени: удалить его из формы базы нельзя."));
            return;
        }
        if (QMessageBox::question(
                this, QStringLiteral("Удалить элемент"),
                QStringLiteral("Удалить «%1» из формы «%2»?%3\nРезервной копии у формы из "
                               "базы нет: отменить удаление можно только повторной правкой.")
                    .arg(name, title_, nestedNote)) != QMessageBox::Yes) {
            return;
        }
        QString error;
        if (!removeItemHandler_(name, &error)) {
            QMessageBox::warning(
                this, QStringLiteral("Удалить элемент"),
                QStringLiteral("Не удалось удалить элемент:\n%1").arg(error));
            return;
        }
        // Открытую вкладку перечитал обработчик; выделения после удаления нет.
        hint_->setText(QStringLiteral("Элемент «%1» удалён из формы «%2»").arg(name, title_));
        return;
    }
    // Писатель XML-выгрузки адресует элемент своим `id`.  У бинарной формы
    // такого атрибута нет: её обработчик ищет элемент по имени, поэтому
    // проверка id стоит только на пути Form.xml.
    if (selectedItem_->id.empty()) {
        return;
    }
    if (QMessageBox::question(
            this, QStringLiteral("Удалить элемент"),
            QStringLiteral("Удалить «%1» из Form.xml?%2 Действие можно отменить "
                           "только из резервной копии.")
                .arg(name.isEmpty() ? toQString(selectedItem_->id) : name, nestedNote)) !=
        QMessageBox::Yes) {
        return;
    }
    const std::u16string id = selectedItem_->id;
    v8::form::FormSaveResult result;
#if defined(_WIN32)
    const std::filesystem::path path(elementName_.toStdWString());
#else
    const std::filesystem::path path = std::filesystem::u8path(elementName_.toStdString());
#endif
    if (!v8::form::removeFormItem(path, id, selectedItem_->name, &result)) {
        QMessageBox::warning(
            this, QStringLiteral("Удалить элемент"),
            QStringLiteral("Не удалось удалить элемент:\n%1")
                .arg(QString::fromStdString(result.error)));
        return;
    }
    reloadFromXml();
    hint_->setText(QStringLiteral("Элемент удалён из Form.xml") +
                   (result.backup.empty()
                        ? QString()
                        : QStringLiteral(" · резервная копия ") +
                              QFileInfo(QString::fromStdString(result.backup)).fileName()));
}

void FormView::moveSelectedItem(int offset) {
    const HistoryGuard history(this);
    if (selectedItem_ == nullptr) {
        return;
    }
    const QString name = toQString(selectedItem_->name);
    if (moveItemHandler_ != nullptr) {
        if (name.isEmpty()) {
            hint_->setText(QStringLiteral("У элемента нет имени: порядок в форме базы не меняется."));
            return;
        }
        QString error;
        if (!moveItemHandler_(name, offset, &error)) {
            hint_->setText(error);
            return;
        }
        hint_->setText(QStringLiteral("Элемент «%1» перемещён %2")
                           .arg(name, offset < 0 ? QStringLiteral("выше")
                                                 : QStringLiteral("ниже")));
        return;
    }
    // У XML-выгрузки элемент адресуется атрибутом `id`; у бинарной формы
    // атрибута нет, а её обработчик переставляет элемент по имени.
    if (selectedItem_->id.empty()) {
        return;
    }
    v8::form::FormSaveResult result;
#if defined(_WIN32)
    const std::filesystem::path path(elementName_.toStdWString());
#else
    const std::filesystem::path path = std::filesystem::u8path(elementName_.toStdString());
#endif
    if (!v8::form::moveFormItem(path, selectedItem_->id, selectedItem_->name,
                                offset, &result)) {
        hint_->setText(QString::fromStdString(result.error));
        return;
    }
    reloadFromXml(name);
    hint_->setText(QStringLiteral("Порядок элемента изменён") +
                   (result.backup.empty()
                        ? QString()
                        : QStringLiteral(" · резервная копия ") +
                              QFileInfo(QString::fromStdString(result.backup)).fileName()));
}

const v8::form::Item* FormView::parentGroupOf(const v8::form::Item* item) const {
    if (item == nullptr) {
        return nullptr;
    }
    const auto found = treeNodes_.constFind(reinterpret_cast<quintptr>(item));
    if (found == treeNodes_.constEnd()) {
        return nullptr;
    }
    QTreeWidgetItem* parent = found.value()->parent();
    if (parent == nullptr) {
        return nullptr;
    }
    const qulonglong pointer = parent->data(0, Qt::UserRole).value<qulonglong>();
    return pointer != 0 ? reinterpret_cast<const v8::form::Item*>(pointer) : nullptr;
}

void FormView::moveSelectedFieldToGroup() {
    const HistoryGuard history(this);
    if (selectedItem_ == nullptr || moveFieldToGroupHandler_ == nullptr ||
        selectedItem_->type != v8::form::ItemType::Field) {
        return;
    }
    const QString fieldName = toQString(selectedItem_->name);
    if (fieldName.isEmpty()) {
        return;
    }
    const v8::form::Item* currentGroup = parentGroupOf(selectedItem_);
    QStringList labels;
    std::vector<const v8::form::Item*> targets;
    collectFieldGroupTargets(form_.items, currentGroup, 0, &labels, &targets);
    if (labels.isEmpty()) {
        hint_->setText(
            QStringLiteral("В форме нет другой группы или страницы для этого поля."));
        return;
    }
    bool ok = false;
    const QString selected = QInputDialog::getItem(
        this, QStringLiteral("Поле в группу"),
        QStringLiteral("Куда перенести поле «%1»?").arg(fieldName), labels, 0, false, &ok);
    if (!ok || selected.isEmpty()) {
        return;
    }
    const int index = labels.indexOf(selected);
    if (index < 0 || static_cast<std::size_t>(index) >= targets.size()) {
        return;
    }
    const QString groupName = toQString(targets[static_cast<std::size_t>(index)]->name);
    QString error;
    if (!moveFieldToGroupHandler_(fieldName, groupName, &error)) {
        QMessageBox::warning(
            this, QStringLiteral("Поле в группу"),
            error.isEmpty() ? QStringLiteral("Не удалось перенести поле.") : error);
        return;
    }
    hint_->setText(QStringLiteral("Поле «%1» помещено в «%2»").arg(fieldName, groupName));
}

void FormView::moveSelectedFieldOutOfGroup() {
    const HistoryGuard history(this);
    if (selectedItem_ == nullptr || moveFieldOutOfGroupHandler_ == nullptr ||
        selectedItem_->type != v8::form::ItemType::Field) {
        return;
    }
    const v8::form::Item* parent = parentGroupOf(selectedItem_);
    const QString fieldName = toQString(selectedItem_->name);
    if (parent == nullptr || parent->type != v8::form::ItemType::Group ||
        fieldName.isEmpty()) {
        return;
    }
    // Имя необязательно в API и проверяется только для группы/страницы.  Если
    // поле лежит глубже в служебном контейнере, пустое имя всё равно вернёт
    // его на верхний уровень.
    QString groupName;
    if ((parent->groupKind == 4 || parent->groupKind == 5) && !parent->name.empty()) {
        groupName = toQString(parent->name);
    }
    QString error;
    if (!moveFieldOutOfGroupHandler_(fieldName, groupName, &error)) {
        QMessageBox::warning(
            this, QStringLiteral("Поле из группы"),
            error.isEmpty() ? QStringLiteral("Не удалось вернуть поле на верхний уровень.")
                            : error);
        return;
    }
    hint_->setText(QStringLiteral("Поле «%1» возвращено на верхний уровень формы")
                       .arg(fieldName));
}

void FormView::moveSelectedFieldInGroup(bool up) {
    const HistoryGuard history(this);
    if (selectedItem_ == nullptr || moveFieldInGroupHandler_ == nullptr ||
        selectedItem_->type != v8::form::ItemType::Field) {
        return;
    }
    const v8::form::Item* parent = parentGroupOf(selectedItem_);
    const QString fieldName = toQString(selectedItem_->name);
    if (parent == nullptr || parent->type != v8::form::ItemType::Group ||
        (parent->groupKind != 4 && parent->groupKind != 5) || parent->name.empty() ||
        fieldName.isEmpty()) {
        return;
    }
    const QString groupName = toQString(parent->name);
    QString error;
    if (!moveFieldInGroupHandler_(fieldName, groupName, up, &error)) {
        QMessageBox::warning(
            this, QStringLiteral("Порядок в группе"),
            error.isEmpty() ? QStringLiteral("Не удалось переставить поле.") : error);
        return;
    }
    hint_->setText(QStringLiteral("Поле «%1» перемещено %2 в «%3»")
                       .arg(fieldName, up ? QStringLiteral("выше") : QStringLiteral("ниже"),
                            groupName));
}

bool FormView::canDragStructureItem(const QString& fieldName) const {
    const v8::form::Item* field =
        findFormItem(form_.items, fieldName.toStdU16String());
    if (field == nullptr || field->type != v8::form::ItemType::Field) {
        return false;
    }
    const v8::form::Item* parent = parentGroupOf(field);
    const bool inGroup =
        parent != nullptr && parent->type == v8::form::ItemType::Group;
    const bool inNamedGroup =
        inGroup && (parent->groupKind == 4 || parent->groupKind == 5) &&
        !parent->name.empty();
    if (inNamedGroup && moveFieldInGroupHandler_ != nullptr) {
        bool sibling = false;
        for (const v8::form::Item& child : parent->children) {
            if (child.type == v8::form::ItemType::Field && &child != field) {
                sibling = true;
                break;
            }
        }
        if (sibling) {
            return true;
        }
    }
    if (inGroup && moveFieldOutOfGroupHandler_ != nullptr) {
        return true;
    }
    if (moveFieldToGroupHandler_ != nullptr) {
        QStringList labels;
        std::vector<const v8::form::Item*> targets;
        collectFieldGroupTargets(form_.items, inGroup ? parent : nullptr, 0, &labels, &targets);
        if (!targets.empty()) {
            return true;
        }
    }
    return false;
}

bool FormView::canDropStructureField(const QString& fieldName, const QString& targetName,
                                     bool targetRoot, bool targetGroup, int edge) const {
    Q_UNUSED(edge);
    const std::u16string fieldKey = fieldName.toStdU16String();
    const v8::form::Item* field = findFormItem(form_.items, fieldKey);
    if (field == nullptr || field->type != v8::form::ItemType::Field || fieldName.isEmpty()) {
        return false;
    }
    const v8::form::Item* parent = parentGroupOf(field);
    const bool inGroup =
        parent != nullptr && parent->type == v8::form::ItemType::Group;
    const bool inNamedGroup =
        inGroup && (parent->groupKind == 4 || parent->groupKind == 5) &&
        !parent->name.empty();
    if (targetRoot) {
        return inGroup && moveFieldOutOfGroupHandler_ != nullptr;
    }
    const v8::form::Item* target =
        findFormItem(form_.items, targetName.toStdU16String());
    if (target == nullptr) {
        return false;
    }
    if (targetGroup) {
        if (moveFieldToGroupHandler_ == nullptr || target->type != v8::form::ItemType::Group ||
            (target->groupKind != 4 && target->groupKind != 5) || target->name.empty() ||
            target == parent) {
            return false;
        }
        return true;
    }
    if (target->type != v8::form::ItemType::Field || target == field) {
        return false;
    }
    const v8::form::Item* targetParent = parentGroupOf(target);
    if (targetParent == parent) {
        return inNamedGroup && moveFieldInGroupHandler_ != nullptr;
    }
    return targetParent != nullptr && targetParent->type == v8::form::ItemType::Group &&
           (targetParent->groupKind == 4 || targetParent->groupKind == 5) &&
           !targetParent->name.empty() && moveFieldToGroupHandler_ != nullptr;
}

void FormView::dropStructureField(const QString& fieldName, const QString& targetName,
                                  bool targetRoot, bool targetGroup, int edge) {
    if (!canDropStructureField(fieldName, targetName, targetRoot, targetGroup, edge)) {
        return;
    }
    const HistoryGuard history(this);
    const std::u16string fieldKey = fieldName.toStdU16String();
    const v8::form::Item* field = findFormItem(form_.items, fieldKey);
    if (field == nullptr) {
        return;
    }
    const v8::form::Item* parent = parentGroupOf(field);
    const bool inNamedGroup =
        parent != nullptr && parent->type == v8::form::ItemType::Group &&
        (parent->groupKind == 4 || parent->groupKind == 5) && !parent->name.empty();
    QString error;
    bool ok = false;
    QString done;
    if (targetRoot) {
        const QString groupName = inNamedGroup ? toQString(parent->name) : QString();
        ok = moveFieldOutOfGroupHandler_(fieldName, groupName, &error);
        done = QStringLiteral("Поле «%1» возвращено на верхний уровень формы").arg(fieldName);
    } else {
        const v8::form::Item* target =
            findFormItem(form_.items, targetName.toStdU16String());
        if (target == nullptr) {
            return;
        }
        if (targetGroup) {
            ok = moveFieldToGroupHandler_(fieldName, targetName, &error);
            done = QStringLiteral("Поле «%1» помещено в «%2»").arg(fieldName, targetName);
        } else {
            const v8::form::Item* targetParent = parentGroupOf(target);
            if (targetParent == parent) {
                const auto fieldIndex = [](const v8::form::Item* group,
                                           std::u16string_view name) {
                    int index = 0;
                    for (const v8::form::Item& child : group->children) {
                        if (child.type != v8::form::ItemType::Field) {
                            continue;
                        }
                        if (v8::base::equalsIgnoreCase(child.name, name)) {
                            return index;
                        }
                        ++index;
                    }
                    return -1;
                };
                const int from = fieldIndex(parent, field->name);
                const int to = fieldIndex(targetParent, target->name);
                if (from < 0 || to < 0 || from == to || parent->name.empty()) {
                    return;
                }
                const bool up = to < from;
                ok = moveFieldInGroupHandler_(fieldName, toQString(parent->name), up, &error);
                done = QStringLiteral("Поле «%1» перемещено %2 в «%3»")
                           .arg(fieldName, up ? QStringLiteral("выше") : QStringLiteral("ниже"),
                                toQString(parent->name));
            } else if (targetParent != nullptr &&
                       targetParent->type == v8::form::ItemType::Group &&
                       (targetParent->groupKind == 4 || targetParent->groupKind == 5) &&
                       !targetParent->name.empty()) {
                const QString groupName = toQString(targetParent->name);
                ok = moveFieldToGroupHandler_(fieldName, groupName, &error);
                done = QStringLiteral("Поле «%1» помещено в «%2»").arg(fieldName, groupName);
            } else {
                return;
            }
        }
    }
    if (!ok) {
        hint_->setText(error.isEmpty()
                           ? QStringLiteral("Не удалось перенести поле «%1»").arg(fieldName)
                           : error);
        return;
    }
    hint_->setText(done);
}

void FormView::showStructureMenu(const QPoint& position) {
    QTreeWidgetItem* node = tree_->itemAt(position);
    if (node == nullptr) {
        node = tree_->currentItem();
    }
    if (node == nullptr) {
        return;
    }
    if (node != tree_->currentItem()) {
        tree_->setCurrentItem(node);
    }
    const auto pointer = node->data(0, Qt::UserRole).value<qulonglong>();
    const auto* item = pointer != 0 ? reinterpret_cast<const v8::form::Item*>(pointer)
                                    : nullptr;
    if (item == nullptr) {
        return;
    }
    const bool xmlSource =
        elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive);
    const bool group = item->type == v8::form::ItemType::Group;
    const bool commandBar = item->type == v8::form::ItemType::AutoCommandBar;
    const bool canAddField = group && (xmlSource || addFieldHandler_ != nullptr);
    // Группа у формы из базы пишется своим писателем: у справочника и
    // документа он общий (ADR-0067, ADR-0165), поэтому группа добавляется и
    // в форму объекта, открытую из базы.
    const bool canAddGroup = group && (xmlSource || addGroupHandler_ != nullptr);
    const bool canAddButton =
        (group || commandBar) && (xmlSource || addButtonHandler_ != nullptr);
    // Удаление и порядок: у формы из базы их выполняет писатель payload
    // (ADR-0177), у XML-выгрузки — редактор Form.xml.
    const bool canRemove = xmlSource || removeItemHandler_ != nullptr;
    const bool canMove = xmlSource || moveItemHandler_ != nullptr;

    // Переносы между группами — только для поля: так их адресуют писатели
    // внешней формы.  Группа/страница выбирается из дерева модели, текущий
    // контейнер в список не попадает (он уже выбран).
    const bool isField = item->type == v8::form::ItemType::Field;
    const v8::form::Item* parent = parentGroupOf(item);
    const bool inGroup = parent != nullptr && parent->type == v8::form::ItemType::Group;
    const bool inNamedGroup =
        inGroup && (parent->groupKind == 4 || parent->groupKind == 5) && !parent->name.empty();
    const QString fieldName = toQString(item->name);
    QStringList targetLabels;
    std::vector<const v8::form::Item*> targetGroups;
    if (isField && !fieldName.isEmpty() && moveFieldToGroupHandler_ != nullptr) {
        collectFieldGroupTargets(form_.items, inGroup ? parent : nullptr, 0, &targetLabels,
                                 &targetGroups);
    }
    bool hasFieldBefore = false;
    bool hasFieldAfter = false;
    if (isField && inNamedGroup) {
        bool current = false;
        for (const v8::form::Item& child : parent->children) {
            if (child.type != v8::form::ItemType::Field) {
                continue;
            }
            if (&child == item) {
                current = true;
            } else if (current) {
                hasFieldAfter = true;
            } else {
                hasFieldBefore = true;
            }
        }
    }
    const bool canMoveToGroup =
        isField && !fieldName.isEmpty() && moveFieldToGroupHandler_ != nullptr &&
        !targetGroups.empty();
    const bool canMoveOutOfGroup =
        isField && !fieldName.isEmpty() && inGroup && moveFieldOutOfGroupHandler_ != nullptr;
    const bool canMoveInGroupUp = isField && inNamedGroup &&
                                  moveFieldInGroupHandler_ != nullptr && hasFieldBefore;
    const bool canMoveInGroupDown = isField && inNamedGroup &&
                                    moveFieldInGroupHandler_ != nullptr && hasFieldAfter;

    QMenu menu(this);
    QAction* addElement = menu.addAction(QStringLiteral("Добавить элемент…"));
    addElement->setEnabled(!availableElementKinds().isEmpty());
    connect(addElement, &QAction::triggered, this, [this] { openAddElementPicker(); });
    menu.addSeparator();
    QAction* addField = menu.addAction(QStringLiteral("Добавить поле…"));
    addField->setEnabled(canAddField);
    connect(addField, &QAction::triggered, this, [this] { addFieldToForm(); });
    QAction* addGroup = menu.addAction(QStringLiteral("Добавить группу…"));
    addGroup->setEnabled(canAddGroup);
    connect(addGroup, &QAction::triggered, this, [this] { addGroupToForm(); });
    QAction* addButton = menu.addAction(QStringLiteral("Добавить кнопку…"));
    addButton->setEnabled(canAddButton);
    connect(addButton, &QAction::triggered, this, [this] { addButtonToForm(); });
    // Надпись пишется только в форму из базы: контейнер — выбранная группа
    // или страница, иначе верхний уровень (ADR-0179).
    QAction* addDecoration = menu.addAction(QStringLiteral("Добавить надпись…"));
    addDecoration->setEnabled(!xmlSource && addDecorationHandler_ != nullptr);
    connect(addDecoration, &QAction::triggered, this, [this] { addDecorationToForm(); });
    // Страницы тоже есть только у формы из базы: группа страниц ложится в
    // выбранную группу или страницу, страница — в выбранную группу страниц
    // (ADR-0180).
    const bool pagesSelected = group && item->groupKind == 3;
    QAction* addPages = menu.addAction(QStringLiteral("Добавить страницы…"));
    addPages->setEnabled(!xmlSource && addPagesHandler_ != nullptr);
    connect(addPages, &QAction::triggered, this, [this] { addPagesToForm(); });
    QAction* addPage = menu.addAction(QStringLiteral("Добавить страницу…"));
    addPage->setEnabled(!xmlSource && addPageHandler_ != nullptr && pagesSelected);
    connect(addPage, &QAction::triggered, this, [this] { addPageToForm(); });
    menu.addSeparator();

    QAction* properties = menu.addAction(QStringLiteral("Свойства"));
    properties->setShortcut(QKeySequence(Qt::Key_F2));
    connect(properties, &QAction::triggered, this, [this] { editSelectedProperties(); });
    menu.addSeparator();

    QAction* remove = menu.addAction(QStringLiteral("Удалить"));
    remove->setShortcut(QKeySequence::Delete);
    remove->setEnabled(canRemove);
    connect(remove, &QAction::triggered, this, [this] { removeSelectedItem(); });
    QAction* up = menu.addAction(QStringLiteral("Переместить вверх"));
    up->setEnabled(canMove);
    connect(up, &QAction::triggered, this, [this] { moveSelectedItem(-1); });
    QAction* down = menu.addAction(QStringLiteral("Переместить вниз"));
    down->setEnabled(canMove);
    connect(down, &QAction::triggered, this, [this] { moveSelectedItem(1); });
    menu.addSeparator();
    QAction* toGroup = menu.addAction(QStringLiteral("В группу…"));
    toGroup->setEnabled(canMoveToGroup);
    connect(toGroup, &QAction::triggered, this, [this] { moveSelectedFieldToGroup(); });
    QAction* outOfGroup = menu.addAction(QStringLiteral("Из группы"));
    outOfGroup->setEnabled(canMoveOutOfGroup);
    connect(outOfGroup, &QAction::triggered, this, [this] { moveSelectedFieldOutOfGroup(); });
    QAction* inGroupUp = menu.addAction(QStringLiteral("В группе выше"));
    inGroupUp->setEnabled(canMoveInGroupUp);
    connect(inGroupUp, &QAction::triggered, this, [this] { moveSelectedFieldInGroup(true); });
    QAction* inGroupDown = menu.addAction(QStringLiteral("В группе ниже"));
    inGroupDown->setEnabled(canMoveInGroupDown);
    connect(inGroupDown, &QAction::triggered, this, [this] { moveSelectedFieldInGroup(false); });

    menu.exec(tree_->viewport()->mapToGlobal(position));
}

void FormView::editSelectedProperties() {
    // В одиночном режиме у вида есть своя закладка «Свойства»; в оболочке
    // свойства показывает общий инспектор в правом доке (ADR-0167).
    if (leftTabs_ != nullptr && leftTabs_->count() > 1) {
        leftTabs_->setCurrentIndex(1);
    }
    if (selectionHandler_) {
        selectionHandler_();
    }
    if (objectInspector_ != nullptr) {
        objectInspector_->setFocus();
    }
}

void FormView::applyStructureFilter(const QString& text) {
    if (tree_ == nullptr) {
        return;
    }
    const QString needle = text.trimmed();
    const std::function<bool(QTreeWidgetItem*)> apply = [&](QTreeWidgetItem* item) {
        const bool selfMatch =
            needle.isEmpty() ||
            item->text(0).contains(needle, Qt::CaseInsensitive) ||
            item->text(1).contains(needle, Qt::CaseInsensitive) ||
            item->toolTip(0).contains(needle, Qt::CaseInsensitive);
        bool childMatch = false;
        for (int index = 0; index < item->childCount(); ++index) {
            if (apply(item->child(index))) {
                childMatch = true;
            }
        }
        const bool visible = selfMatch || childMatch;
        item->setHidden(!visible);
        if (!needle.isEmpty() && visible) {
            item->setExpanded(true);
        }
        return visible;
    };
    for (int index = 0; index < tree_->topLevelItemCount(); ++index) {
        apply(tree_->topLevelItem(index));
    }
}

bool FormView::selectFirstVisibleItem() {
    if (structureFilter_ == nullptr || structureFilter_->text().trimmed().isEmpty()) {
        return false;
    }
    const QString needle = structureFilter_->text().trimmed();
    QTreeWidgetItemIterator it(tree_);
    while (*it != nullptr) {
        QTreeWidgetItem* item = *it;
        const bool matches = item->text(0).contains(needle, Qt::CaseInsensitive) ||
                             item->text(1).contains(needle, Qt::CaseInsensitive) ||
                             item->toolTip(0).contains(needle, Qt::CaseInsensitive);
        if (!item->isHidden() &&
            item->data(0, Qt::UserRole).value<qulonglong>() != 0 && matches) {
            tree_->setCurrentItem(item);
            tree_->scrollToItem(item);
            return true;
        }
        ++it;
    }
    return false;
}

void FormView::focusStructureSearch() {
    if (structureFilter_ != nullptr) {
        structureFilter_->setFocus();
        structureFilter_->selectAll();
    }
}

void FormView::clearStructureFilter() {
    if (structureFilter_ != nullptr) {
        structureFilter_->clear();
    }
}

void FormView::setStructureFilter(const QString& text) {
    if (structureFilter_ != nullptr) {
        structureFilter_->setText(text);
    }
}

void FormView::highlightWidget(QWidget* widget) {
    if (widget == nullptr || selectionOverlay_ == nullptr ||
        !widget->isVisible() || widget->width() <= 0 || widget->height() <= 0) {
        clearHighlight();
        return;
    }
    const QPoint origin = widget->mapTo(previewArea_->viewport(), QPoint(0, 0));
    QRect rect(origin, widget->size());
    rect = rect.adjusted(-2, -2, 2, 2);
    selectionOverlay_->setGeometry(rect);
    selectionOverlay_->show();
    selectionOverlay_->raise();
    previewArea_->ensureWidgetVisible(widget, 24, 24);
}

void FormView::clearHighlight() {
    if (selectionOverlay_ != nullptr) {
        selectionOverlay_->hide();
    }
}

bool FormView::selectFormItem(const QString& name) {
    for (auto it = treeNodes_.constBegin(); it != treeNodes_.constEnd(); ++it) {
        const auto* item = reinterpret_cast<const v8::form::Item*>(it.key());
        if (item != nullptr && toQString(item->name) == name) {
            tree_->setCurrentItem(it.value());
            selectItem(item);
            return true;
        }
    }
    return false;
}

bool FormView::setFormItemTitle(const QString& name, const QString& title) {
    for (auto it = treeNodes_.constBegin(); it != treeNodes_.constEnd(); ++it) {
        auto* item = reinterpret_cast<v8::form::Item*>(it.key());
        if (item == nullptr || toQString(item->name) != name) {
            continue;
        }
        item->title = title.toStdU16String();
        fillTree();
        fillPreview();
        selectItem(item);
        return true;
    }
    return false;
}

bool FormView::eventFilter(QObject* watched, QEvent* event) {
    if (watched == tree_ && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        const bool xmlSource =
            elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive);
        // У формы из базы удаление и порядок пишет её обработчик; без него
        // клавиша молча ничего не делает, а не притворяется сработавшей.
        const bool canRemove = xmlSource || removeItemHandler_ != nullptr;
        const bool canMove = xmlSource || moveItemHandler_ != nullptr;
        if (key->key() == Qt::Key_F2) {
            editSelectedProperties();
            return true;
        }
        if (key->key() == Qt::Key_Delete) {
            if (canRemove) {
                removeSelectedItem();
            }
            return true;
        }
        if (key->modifiers() == Qt::ControlModifier &&
            (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down)) {
            if (canMove) {
                moveSelectedItem(key->key() == Qt::Key_Up ? -1 : 1);
            }
            return true;
        }
        if (key->key() == Qt::Key_Escape && structureFilter_ != nullptr &&
            !structureFilter_->text().isEmpty()) {
            clearStructureFilter();
            return true;
        }
    }
    if (event->type() == QEvent::MouseButtonPress) {
        QWidget* widget = qobject_cast<QWidget*>(watched);
        while (widget != nullptr && !widget->property("v8FormItem").isValid()) {
            widget = widget->parentWidget();
        }
        if (widget != nullptr) {
            const auto pointer = widget->property("v8FormItem").value<qulonglong>();
            if (pointer != 0) {
                selectItem(reinterpret_cast<const v8::form::Item*>(pointer));
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void FormView::fillPreview() {
    // Системный шрифт платформы: под offscreen-платформой база шрифтов пуста,
    // и форма рисовалась бы Inter из Qlementine (ADR-0162).
    v8::formui::style::ensureFormFonts();
    if (formPages_ != nullptr) {
        activePage_ = formPages_->currentIndex();
    }
    formPages_ = nullptr;
    widgets_.clear();
    checkedRadioPaths_.clear();
    clearHighlight();
    // Кнопки с меню принадлежат прежнему превью: после пересборки их адреса
    // недействительны, и поиск по ним был бы обращением к освобождённой
    // памяти.  Открытое меню закрывается вместе с пересборкой.
    previewMenuButtons_.clear();
    if (previewMenu_ != nullptr) {
        previewMenu_->close();
        previewMenu_ = nullptr;
    }
    if (previewLayout_ != nullptr) {
        QLayoutItem* item = nullptr;
        while ((item = previewLayout_->takeAt(0)) != nullptr) {
            if (QWidget* widget = item->widget()) {
                // Отцепляем сразу: deleteLater оставлял старые FieldRow
                // детьми до следующей итерации событий, и выравнивание
                // подписей учитывало уже удалённые строки.
                widget->setParent(nullptr);
                widget->deleteLater();
            }
            delete item;
        }
    }
    if (previewContent_ == nullptr) {
        previewContent_ = new QWidget(previewArea_);
        previewContent_->setObjectName(QStringLiteral("formPreviewContent"));
        previewContent_->setAttribute(Qt::WA_StyledBackground, true);
        // Поверхность формы должна занимать всю видимую область, как окно
        // 1С: тогда таблица с растяжением забирает свободную высоту, а не
        // рисуется высотой в три демонстрационные строки.
        previewContent_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
        previewLayout_ = new QVBoxLayout(previewContent_);
        previewLayout_->setContentsMargins(16, 12, 16, 16);
        previewLayout_->setSpacing(8);
        previewArea_->setWidget(previewContent_);
    }
    // Рамка и фон поверхности формы: это не оболочка, а сама управляемая
    // форма, поэтому цвета берутся из гаммы формы (formui).  У клиента 8.3.27
    // поверхность формы белая от рамки до рамки: и панель команд, и строка
    // «Статус», и лента закладок, и подвал стоят на белом листе, серый
    // #F2F2F2 — фон приложения вокруг формы (снимок
    // `designer-form-avans-platform-osnovnoe.png`, ADR-0158).  Прежний фон
    // формы брался из окна Конфигуратора, а не из клиента.  Строка обновляется
    // при каждой пересборке превью: смена гаммы пересоздаёт контролы, но не
    // сам `previewContent_`.
    previewContent_->setStyleSheet(
        QStringLiteral("QWidget#formPreviewContent { border: 1px solid %1;"
                       " background: %2; }")
            .arg(v8::formui::style::kBorder.name(),
                 v8::formui::style::pageBackground().name()));

    // Автоматическая командная панель формы в дереве скрыта (как в
    // Конфигураторе), но в макете она должна быть сверху.
    for (const v8::form::Item& item : form_.items) {
        if (item.visible && item.type == v8::form::ItemType::AutoCommandBar) {
            if (QWidget* bar = buildCommandBarWidget(item)) {
                previewLayout_->addWidget(bar);
            }
        }
    }
    // Ширина поверхности формы — как у окна клиента 8.3.27 (981×620): лист
    // формы 736 px и поля формы по 16 px, то есть 768 px.  Превью не растёт
    // по содержимому: платформа тоже не расширяет окно под форму, а ужимает
    // последнюю колонку (у клиента поле 259 -> 161 px, ADR-0154).
    constexpr int kPreviewMargin = 16;   // фон формы вокруг листа
    constexpr int kSheetBorder = 1;      // рамка листа
    const int designWidth = v8::formui::layout::kPageContentWidth +
                            2 * v8::formui::style::kPageInset + 2 * kSheetBorder +
                            2 * kPreviewMargin;
    // Для замеров ширину фиксирует `--form-preview-width`: иначе поверхность
    // растягивается на видимую область, и одна и та же форма из базы и из
    // выгрузки даёт разные числа только из-за ширины панелей конструктора
    // (ADR-0210).
    const int surfaceWidth = previewFixedWidth_ > 0 ? previewFixedWidth_ : designWidth;
    // Верх и подвал формы стоят у самой рамки листа (1 px), страницы — в поле
    // страницы 8 px; ширина содержимого страницы — 718 px, как у клиента.
    const int savedContentWidth = contentWidth_;
    contentWidth_ = surfaceWidth - 2 * kPreviewMargin - 2 * v8::formui::style::kFormInset;
    addItemsToLayout(previewLayout_, form_.items, true);
    contentWidth_ = savedContentWidth;

    if (previewFixedWidth_ > 0) {
        previewContent_->setFixedWidth(surfaceWidth);
    } else {
        previewContent_->setMaximumWidth(QWIDGETSIZE_MAX);
        previewContent_->setMinimumWidth(surfaceWidth);
    }

    // `<VerticalScroll>` — свойство формы 1С: слова выгрузки 8.3.27 — `auto`,
    // `use`, `useIfNecessary`, `useWithoutStretch` (замер ADR-0197; позиция
    // записи — блок из 24 полей в конце заголовка, ADR-0198).  Как значения
    // раскладывают форму, измерено в клиенте 8.3.27 (ADR-0199): `auto` и `use`
    // растягивают элементы на свободную высоту и показывают полосу, когда
    // содержимое не помещается; `useIfNecessary` тоже растягивает, но при
    // нехватке высоты сжимает содержимое, а полосу показывает, только когда не
    // помещается уже сжатое; `useWithoutStretch` свободную высоту не
    // распределяет — элементы держат естественный размер.
    const v8::formui::layout::ScrollLayout scroll =
        v8::formui::layout::scrollLayout(form_.verticalScroll);
    // Поверхность формы подстраивается под окно конструктора: фиксированный
    // минимум 620 px (высота окна клиента) в нижней половине редактора не
    // помещался и заставлял прокручивать всю форму, хотя её собственный
    // минимум раскладки меньше.  Прокрутка остаётся только когда содержимое
    // действительно не помещается.  Политика VerticalScroll по-прежнему
    // решает, растягивать ли свободную высоту.
    previewContent_->setMinimumHeight(0);
    previewArea_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

    if (previewLayout_->count() == 0) {
        previewLayout_->addWidget(v8::shell::label(
            QStringLiteral("В форме нет видимых элементов."),
            v8::shell::LabelRole::Hint, previewContent_));
    }
    // Если что-то растягивается по вертикали (таблица или поле с
    // VerticalStretch), добавочный stretch-фактор в конце отнял бы у него
    // свободную высоту.  При `useWithoutStretch` он нужен всегда: свободная
    // высота остаётся внизу, как в клиенте.
    const bool anyGrows =
        std::any_of(form_.items.begin(), form_.items.end(),
                    [](const v8::form::Item& item) {
                        return item.visible &&
                               v8::formui::layout::growsVertically(item);
                    });
    if (!scroll.stretchesVertical || !anyGrows) {
        previewLayout_->addStretch(1);
    }
}

int FormView::captionAdvance(const v8::form::Item& item) const {
    const QFontMetrics metrics(v8::formui::style::font());
    return metrics.horizontalAdvance(fieldCaption(form_, item) + QStringLiteral(":"));
}

bool FormView::usesColumnCaption(const v8::form::Item& item) const {
    return item.type == v8::form::ItemType::Field && item.showTitle &&
           item.titleLocation != v8::form::TitleLocation::None &&
           (item.titleLocation == v8::form::TitleLocation::Auto ||
            item.titleLocation == v8::form::TitleLocation::Left) &&
           !fieldCaption(form_, item).isEmpty();
}

bool FormView::isValueLabel(const v8::form::Item& item) const {
    // Правило «надпись без подписи» живёт в раскладке (ADR-0209): у поля без
    // своего текста и с выключенным заголовком платформа выводит значение, а
    // место отводит объявленной шириной.  Здесь к нему добавляется только
    // проверка подписи, которую форма может вывести из синонима реквизита
    // (`DataPath`) — раскладка описания объекта не видит.
    if (!v8::formui::layout::isValueLabel(item)) {
        return false;
    }
    const bool captionVisible = item.showTitle &&
                                item.titleLocation != v8::form::TitleLocation::None &&
                                !fieldCaption(form_, item).isEmpty();
    return !captionVisible;
}

int FormView::captionColumnWidth(const std::vector<v8::form::Item>& items) const {
    int width = 0;
    for (const v8::form::Item& item : items) {
        if (!item.visible) {
            continue;
        }
        if (item.type == v8::form::ItemType::Field) {
            if (usesColumnCaption(item)) {
                // Колонка подписей: у платформы от левой кромки подписи до
                // поля 9 px, а FieldRow кладёт между подписью и полем ещё
                // 4 px зазора, поэтому здесь 5.  У клиента 8.3.27 «Номер:»
                // 236…275 при поле 352 (содержимое страницы 232), у
                // «Подотчетного лица» 111 px подписи и то же поле 352, а у
                // «Статуса» преамбулы — 38 и 273 при листе 224 (ADR-0162).
                width = std::max(width, captionAdvance(item) + v8::formui::layout::kCaptionColumnExtra);
            }
            continue;
        }
        if (item.type != v8::form::ItemType::Group) {
            continue;
        }
        // Страницы, командные панели и группы-колонки таблиц — отдельные
        // контейнеры; вложенная вертикальная группа считает колонку сама
        // (в 1С у неё свой ThroughAlign).
        const bool ownContainer = item.groupKind == 3 || item.groupKind == 4 ||
                                  item.groupKind == 6 || item.groupKind == 8 ||
                                  item.groupKind == 9;
        if (ownContainer) {
            continue;
        }
        if (v8::formui::layout::isHorizontal(item)) {
            // У горизонтального ряда в колонку родителя входит только первая
            // колонка: у клиента «Комментарий» страницы начинается на 352, как
            // и поля шапки, а не на 621, где стоят подписи правой колонки
            // (ADR-0154).
            for (const v8::form::Item& first : item.children) {
                if (!first.visible) {
                    continue;
                }
                if (first.type == v8::form::ItemType::Group) {
                    width = std::max(width, captionColumnWidth(first.children));
                } else if (usesColumnCaption(first)) {
                    width = std::max(width, captionAdvance(first) + 4);
                }
                break;
            }
            continue;
        }
        // Вложенная вертикальная группа считает колонку сама: у подвала формы
        // «Состояние ЭДО» (110 px) не сдвигает «Статус» преамбулы, который у
        // клиента стоит через 41 px (ADR-0154).
    }
    return std::clamp(width, 0, 260);
}

const v8::form::Attribute* FormView::formAttributeAt(const v8::form::Item& item) const {
    if (item.dataPath.empty()) {
        return nullptr;
    }
    const std::u16string& path = item.dataPath;
    // `Имя` — сам реквизит формы.
    for (const v8::form::Attribute& attribute : form_.attributes) {
        if (v8::base::equalsIgnoreCase(attribute.name, path)) {
            return &attribute;
        }
    }
    const std::size_t dot = path.find(u'.');
    if (dot == std::u16string::npos) {
        return nullptr;
    }
    // `Имя.Колонка` — колонка таблицы значений: искать её по последнему
    // отрезку нельзя, «Данные» и «Пометка» есть у многих таблиц формы, и поле
    // получало вид чужой колонки (ADR-0230).
    const std::u16string head = path.substr(0, dot);
    const std::u16string tail = path.substr(dot + 1);
    bool headMatched = false;
    for (const v8::form::Attribute& attribute : form_.attributes) {
        if (!v8::base::equalsIgnoreCase(attribute.name, head)) {
            continue;
        }
        headMatched = true;
        for (const v8::form::Attribute& column : attribute.columns) {
            if (v8::base::equalsIgnoreCase(column.name, tail)) {
                return &column;
            }
        }
        break;
    }
    // Корень пути — реквизит формы, а колонки с таким именем у него нет: тип
    // колонки форма не объявляет (колонки динамического списка задаёт запрос, а
    // не форма), и искать реквизит по последнему отрезку нельзя — у списка
    // «Валюта» нашёлся бы одноимённый реквизит формы с чужим типом (ADR-0230).
    if (headMatched) {
        return nullptr;
    }
    // Путь реквизита объекта (`Объект.Реквизит`): реквизит формы с тем же именем
    // берётся по последнему отрезку — так его находили до появления колонок.
    const std::u16string key = path.substr(path.find_last_of(u'.') + 1);
    for (const v8::form::Attribute& attribute : form_.attributes) {
        if (v8::base::equalsIgnoreCase(attribute.name, key)) {
            return &attribute;
        }
    }
    return nullptr;
}

v8::form::ValueKind FormView::formAttributeValueKind(const v8::form::Item& item) const {
    const v8::form::Attribute* attribute = formAttributeAt(item);
    return attribute == nullptr ? v8::form::ValueKind::Unknown : attribute->kind;
}

v8::form::ValueKind FormView::fieldValueKind(const v8::form::Item& item) const {
    v8::form::ValueKind valueKind = item.valueKind;
    if (valueKind != v8::form::ValueKind::Unknown || item.dataPath.empty()) {
        return valueKind;
    }
    // Вид значения может прийти из описания объекта (`applyObjectInfo`), а у
    // реквизитов самой формы («НачальныйОстатокПерерасход») тип записан в
    // `<Attributes>` формы: без него поля-итоги не получают числовой вид.
    return formAttributeValueKind(item);
}

bool FormView::fieldUsesTextEdit(const v8::form::Item& item) const {
    // `<TextEdit>false</TextEdit>` у самого поля отменяет многострочный
    // редактор, даже если реквизит — строка неограниченной длины.  Так записано
    // поле «Вариант заполнения» обработки «Выгрузка базы товаров ВТСД»:
    // `<ListChoiceMode>true</ListChoiceMode>` и `<TextEdit>false</TextEdit>`,
    // у клиента 1С это однострочный список выбора (ADR-0230).
    return v8::formui::layout::usesMultiLineEditor(item, fieldValueKind(item),
                                                   fieldMultiLine(item));
}

bool FormView::fieldMultiLine(const v8::form::Item& item) const {
    if (item.multiLine) {
        return true;
    }
    // `<MultiLine>` реквизита формы или колонки таблицы значений: путь
    // `Таблица.Колонка` разрешается через колонку, а не по последнему отрезку.
    const v8::form::Attribute* attribute = formAttributeAt(item);
    return attribute != nullptr && attribute->multiLine;
}

bool FormView::isDateField(const v8::form::Item& item) const {
    return item.fieldKind == v8::form::FieldKind::Calendar ||
           (item.fieldKind != v8::form::FieldKind::CheckBox &&
            item.fieldKind != v8::form::FieldKind::RadioButton &&
            fieldValueKind(item) == v8::form::ValueKind::Date);
}

int FormView::preferredEditorWidth(const v8::form::Item& item) const {
    const v8::form::ValueKind kind = fieldValueKind(item);
    // Объявленная ширина поля (`Width` или `MaxWidth` с выключенной
    // автомаксимальной) — ширина редактора вместе с теми полосами, которые в
    // неё не входят: календарём и стрелкой списка (ADR-0161).
    const int declared = v8::formui::layout::declaredFieldWidth(item, kind);
    if (declared > 0) {
        return declared;
    }
    const bool reference = kind == v8::form::ValueKind::Reference;
    const QFontMetrics metrics(v8::formui::style::font());
    switch (item.fieldKind) {
    case v8::form::FieldKind::CheckBox:
        return v8::formui::style::kCheckSize;
    case v8::form::FieldKind::RadioButton: {
        int widest = 0;
        if (item.choiceItems.empty()) {
            widest = metrics.horizontalAdvance(fieldCaption(form_, item));
        } else {
            for (const std::u16string& choice : item.choiceItems) {
                widest = std::max(widest, metrics.horizontalAdvance(toQString(choice)));
            }
        }
        return v8::formui::style::kCheckSize + 4 + widest;
    }
    case v8::form::FieldKind::Calendar:
        return v8::formui::layout::kDateAutoWidth;
    case v8::form::FieldKind::SpreadSheetDocument:
        return 320;
    case v8::form::FieldKind::Label:
        return 0;
    case v8::form::FieldKind::Input:
    case v8::form::FieldKind::Unknown:
    default:
        break;
    }
    if (fieldUsesTextEdit(item)) {
        return 240;
    }
    if (kind == v8::form::ValueKind::Date) {
        return v8::formui::layout::kDateAutoWidth;
    }
    if (v8::formui::layout::dropsDownList(item, kind)) {
        return reference ? 280 : 150;
    }
    return reference ? 280 : 210;
}

int FormView::preferredFieldWidth(const v8::form::Item& item) const {
    const int declared = v8::formui::layout::fixedWidth(item);
    int width = preferredEditorWidth(item);
    // У поля без объявленной ширины полоса «перейти» добавляется к тексту:
    // объявленная ширина её включает (ADR-0158).  Календарь и стрелка списка в
    // объявленную ширину не входят — они уже в preferredEditorWidth (ADR-0161).
    if (declared <= 0 && wantsOpenButton(item, fieldValueKind(item))) {
        width += v8::formui::LineEdit::kSegmentWidth;
    }
    return width;
}

int FormView::rowSpacing(const std::vector<v8::form::Item>& items) const {
    bool any = false;
    bool columnsOnly = true;
    for (const v8::form::Item& child : items) {
        if (!isLayoutChild(child)) {
            continue;
        }
        any = true;
        if (child.type != v8::form::ItemType::Group) {
            columnsOnly = false;
        }
    }
    // Между колонками-группами у клиента 6 px (левая колонка шапки 232…610,
    // правая начинается с 621), между полями ряда — 4 px.
    return any && columnsOnly ? v8::formui::layout::kColumnGap : kFieldRowGap;
}

int FormView::preferredItemWidth(const v8::form::Item& item, int captionLabel) const {
    if (item.type == v8::form::ItemType::Field) {
        int width = preferredFieldWidth(item);
        if (usesColumnCaption(item)) {
            const int label = captionLabel > 0 ? captionLabel : captionAdvance(item) + v8::formui::layout::kCaptionColumnExtra;
            width += label + 4;
        }
        return width;
    }
    if (item.type != v8::form::ItemType::Group) {
        return 0;
    }
    if (v8::formui::layout::isHorizontal(item)) {
        return preferredRowWidth(item.children, captionLabel);
    }
    return preferredColumnWidth(item.children);
}

int FormView::preferredColumnWidth(const std::vector<v8::form::Item>& items) const {
    const int label = captionColumnWidth(items);
    const int captionPart = label > 0 ? label + 4 : 0;
    int widest = 0;
    for (const v8::form::Item& child : items) {
        if (!child.visible) {
            continue;
        }
        if (child.type == v8::form::ItemType::Field) {
            // Строка поля — колонка подписей и редактор.
            widest = std::max(widest, captionPart + preferredFieldWidth(child));
        } else {
            // Ряд внутри столбца наследует колонку подписей, поэтому его
            // ширина уже включает её.
            widest = std::max(widest, preferredItemWidth(child, label));
        }
    }
    return widest;
}

int FormView::preferredRowWidth(const std::vector<v8::form::Item>& items,
                                int captionLabel) const {
    const int spacing = rowSpacing(items);
    int width = 0;
    int count = 0;
    bool firstField = true;
    for (const v8::form::Item& child : items) {
        if (!isLayoutChild(child)) {
            continue;
        }
        int childWidth = 0;
        if (child.type == v8::form::ItemType::Field) {
            childWidth = preferredFieldWidth(child);
            if (usesColumnCaption(child)) {
                // Первое поле ряда стоит в колонке родителя, остальные — со
                // своей подписью без лишнего поля: у клиента «от:» (15 px) и
                // поле начинаются через 19 px (ADR-0154).
                const int label =
                    firstField && captionLabel > 0 ? captionLabel : captionAdvance(child);
                childWidth += label + 4;
            }
            firstField = false;
        } else {
            childWidth = preferredItemWidth(child, 0);
        }
        width += childWidth + (count > 0 ? spacing : 0);
        ++count;
    }
    return width;
}

int FormView::minimumItemWidth(const v8::form::Item& item, int captionLabel) const {
    using namespace v8::formui::layout;
    if (item.type == v8::form::ItemType::Field) {
        const int label = usesColumnCaption(item)
                              ? (captionLabel > 0 ? captionLabel : captionAdvance(item))
                              : 0;
        return (label > 0 ? label + 4 : 0) + kMinFieldWidth;
    }
    if (item.type != v8::form::ItemType::Group) {
        return 0;
    }
    if (isHorizontal(item)) {
        const int spacing = rowSpacing(item.children);
        int width = 0;
        int count = 0;
        bool firstField = true;
        for (const v8::form::Item& child : item.children) {
            if (!isLayoutChild(child)) {
                continue;
            }
            int childWidth = 0;
            if (child.type == v8::form::ItemType::Field) {
                const int label = usesColumnCaption(child)
                                      ? (firstField && captionLabel > 0
                                             ? captionLabel
                                             : captionAdvance(child))
                                      : 0;
                childWidth = (label > 0 ? label + 4 : 0) + kMinFieldWidth;
                firstField = false;
            } else {
                childWidth = minimumItemWidth(child, 0);
            }
            width += childWidth + (count > 0 ? spacing : 0);
            ++count;
        }
        return width;
    }
    const int label = captionColumnWidth(item.children);
    return (label > 0 ? label + 4 : 0) + kMinFieldWidth;
}

int FormView::fieldWidth(const v8::form::Item& item) const {
    // Бюджет полосы значений — про поля: у группы явная `Width` остаётся
    // размером, её раскладывает ряд.  Поэтому у поля берётся объявленный размер
    // вместе с полосами, которые в него не входят (ADR-0161).
    const bool field = item.type == v8::form::ItemType::Field;
    int declared = field
                       ? v8::formui::layout::declaredFieldWidth(item, fieldValueKind(item))
                       : v8::formui::layout::fixedWidth(item);
    if (declared <= 0) {
        return -1;
    }
    if (field && editorBudget_ > 0) {
        declared = std::min(declared, editorBudget_);
    }
    return std::max(v8::formui::layout::kMinFieldWidth, declared);
}

void FormView::addItemsToLayout(QVBoxLayout* layout,
                                const std::vector<v8::form::Item>& items,
                                bool inset) {
    using namespace v8::formui::layout;
    const int savedCaptionWidth = captionWidth_;
    const int savedEditorBudget = editorBudget_;
    captionWidth_ = captionColumnWidth(items);
    // Полоса значений контейнера: из ширины содержимого вычитаются колонка
    // подписей и 4 px до поля.  У страницы «Комментарий» получает 718 − 120 =
    // 598 px вместо объявленных 694 (снимок 8.3.27, ADR-0154).
    editorBudget_ = contentWidth_ > 0
                        ? std::max(kMinFieldWidth, contentWidth_ - captionWidth_ - 4)
                        : 0;
    for (const v8::form::Item& item : items) {
        if (!item.visible) {
            continue;
        }
        // Командная панель таблицы («Добавить», «Добавить билет», «Разбить
        // строку») — полосой над шапкой, как в 1С: в форме она лежит дочерним
        // узлом таблицы, а не отдельным элементом страницы.
        if (item.type == v8::form::ItemType::Table) {
            if (QWidget* tableBar = buildTableCommandBarWidget(item)) {
                layout->addWidget(tableBar);
            }
        }
        QWidget* widget = buildItemWidget(item);
        if (widget == nullptr) {
            continue;
        }
        registerWidget(item, widget);
        applyItemGeometry(widget, item);
        // Верх и подвал формы стоят вплотную к листу (1 px у его рамки), а
        // страницы — в поле страницы 8 px: у клиента «Статус:» начинается на
        // 225 при листе с 224, а содержимое страницы — на 232 (ADR-0162).
        if (inset && !isPages(item)) {
            auto* holder = new QWidget(previewContent_);
            auto* holderLayout = new QHBoxLayout(holder);
            holderLayout->setContentsMargins(v8::formui::style::kFormInset, 0,
                                             v8::formui::style::kFormInset, 0);
            holderLayout->setSpacing(0);
            holderLayout->addWidget(widget);
            widget = holder;
        }
        // Всплывающая группа с выравниванием вправо (ссылка «Итого» подвала):
        // её ширина — явный Width, поэтому ссылка стоит там же, где её рисует
        // 1С, а не растягивается на всю форму.
        if (item.behavior == v8::form::GroupBehavior::PopUp &&
            item.groupHorizontalAlign >= 0) {
            auto* row = new QWidget(previewContent_);
            auto* rowLayout = new QHBoxLayout(row);
            rowLayout->setContentsMargins(0, 0, 0, 0);
            rowLayout->setSpacing(0);
            if (item.groupHorizontalAlign == 2 || item.groupHorizontalAlign == 1) {
                rowLayout->addStretch(1);
            }
            rowLayout->addWidget(widget);
            if (item.groupHorizontalAlign == 1) {
                rowLayout->addStretch(1);
            }
            layout->addWidget(row);
            continue;
        }
        // Вертикальное место получают элементы, которые в 1С заполняют
        // свободную высоту: поля с VerticalStretch=true, таблицы (у них это
        // умолчание) и контейнеры, внутри которых такая таблица есть.
        int weight = verticalWeight(item);
        if (weight == 0 && growsVertically(item)) {
            weight = 1;
        }
        layout->addWidget(widget, weight);
    }
    captionWidth_ = savedCaptionWidth;
    editorBudget_ = savedEditorBudget;
}

void FormView::applyItemGeometry(QWidget* widget, const v8::form::Item& item) {
    using namespace v8::formui::layout;
    // У поля с подписью слева Width относится к самому полю: редактор уже
    // получил фиксированную ширину в buildFieldWidget, а FieldRow остаётся
    // шириной «подпись + поле».  Фиксировать ещё и строку значило бы отрезать
    // подпись от поля.
    const bool rowCaption =
        item.type == v8::form::ItemType::Field &&
        (item.titleLocation == v8::form::TitleLocation::Auto ||
         item.titleLocation == v8::form::TitleLocation::Left);
    // Надписи значения ширину уже задал buildFieldWidget по объявленному
    // `Width`: нижний предел читаемого поля (60 px) к ней не относится.
    if (const int width = fieldWidth(item);
        width > 0 && !rowCaption && !isValueLabel(item)) {
        widget->setFixedWidth(width);
    }
    if (const int height = fixedHeight(item); height > 0) {
        // У прокручиваемой группы высоту задаёт её QScrollArea: фиксировать
        // ещё и саму группу значило бы отрезать заголовок рамки.
        const bool scrollableGroup =
            item.type == v8::form::ItemType::Group && item.heightUnits > 0;
        if (!scrollableGroup) {
            widget->setFixedHeight(height);
        }
    }
    QSizePolicy policy = widget->sizePolicy();
    if (stretchesHorizontally(item)) {
        policy.setHorizontalPolicy(QSizePolicy::Expanding);
    }
    if (stretchesVertically(item)) {
        policy.setVerticalPolicy(QSizePolicy::Expanding);
    }
    widget->setSizePolicy(policy);
}

bool FormView::layoutGroupChildren(const v8::form::Item& item, QVBoxLayout* body) {
    using namespace v8::formui::layout;
    bool hasChildren = false;

    if (isHorizontal(item)) {
        if (item.columnsCount > 1) {
            // Группа с ColumnsCount: элементы идут построчно по N колонок;
            // колонки делят ширину поровну, как сетка 1С.
            auto* gridWidget = new QWidget(previewContent_);
            auto* grid = new QGridLayout(gridWidget);
            grid->setContentsMargins(0, 0, 0, 0);
            grid->setHorizontalSpacing(12);
            grid->setVerticalSpacing(4);
            const int columns = std::clamp(item.columnsCount, 1, 12);
            int index = 0;
            for (const v8::form::Item& child : item.children) {
                if (!isLayoutChild(child)) {
                    continue;
                }
                QWidget* widget = buildItemWidget(child);
                if (widget == nullptr) {
                    continue;
                }
                registerWidget(child, widget);
                applyItemGeometry(widget, child);
                if (fixedWidth(child) < 0) {
                    widget->setSizePolicy(QSizePolicy::Expanding,
                                          widget->sizePolicy().verticalPolicy());
                }
                grid->addWidget(widget, index / columns, index % columns,
                                Qt::AlignTop);
                ++index;
                hasChildren = true;
            }
            for (int column = 0; column < columns; ++column) {
                grid->setColumnStretch(column, 1);
            }
            if (hasChildren) {
                body->addWidget(gridWidget);
            } else {
                delete gridWidget;
            }
            return hasChildren;
        }

        auto* row = new FormRow(previewContent_);
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        const int spacing = rowSpacing(item.children);
        rowLayout->setSpacing(spacing);
        // Подпись первого поля ряда остаётся в колонке родителя: у платформы
        // «Номер» и «Подотчетное лицо» начинают строку с одной вертикали
        // (снимок 8.3.27: поле «Номера» и поля ниже — 352), а «от:» стоит
        // вплотную к своему полю, то есть у остальных полей ряда колонки нет.
        const int savedRowCaption = captionWidth_;

        // Ширины колонок считаются до сборки: если ряд не помещается в ширину
        // контейнера, излишек отдаёт последняя колонка — у клиента правая
        // колонка шапки получила 329 px вместо 431, поле — 161 вместо 259
        // (ADR-0154).
        std::vector<const v8::form::Item*> children;
        children.reserve(item.children.size());
        for (const v8::form::Item& child : item.children) {
            if (isLayoutChild(child)) {
                children.push_back(&child);
            }
        }
        std::vector<int> widths;
        widths.reserve(children.size());
        bool firstField = true;
        for (const v8::form::Item* child : children) {
            if (child->type != v8::form::ItemType::Field) {
                widths.push_back(preferredItemWidth(*child, 0));
                continue;
            }
            int width = preferredFieldWidth(*child);
            if (usesColumnCaption(*child)) {
                const bool columnCaption = firstField && savedRowCaption > 0;
                width += columnCaption ? savedRowCaption + 4 : captionAdvance(*child) + 4;
            }
            firstField = false;
            widths.push_back(width);
        }
        std::vector<int> minimums;
        minimums.reserve(children.size());
        for (const v8::form::Item* child : children) {
            minimums.push_back(minimumItemWidth(*child, savedRowCaption));
        }
        // Разделители строит раскладка: условия справки ИТС «Разделители
        // элементов» — оба элемента растягиваются, высота каждого не меньше
        // двух строк, ширина каждого больше минимальной и меньше максимальной.
        // Замер 8.3.27 (ADR-0205): у формы документа линия есть в окне 981 px,
        // где колонки шапки ужаты до 379 и 333 px, и её нет в окне 1400 px, где
        // они стоят по своей максимальной ширине.
        const std::vector<int> preferredWidths = widths;
        squeezeRow(widths, minimums, contentWidth_, spacing);
        {
            std::vector<int> rows;
            std::vector<bool> stretch;
            rows.reserve(children.size());
            stretch.reserve(children.size());
            for (const v8::form::Item* child : children) {
                rows.push_back(v8::formui::layout::itemRowCount(*child));
                stretch.push_back(v8::formui::layout::stretchesInRow(*child));
            }
            std::vector<int> separators = v8::formui::layout::rowSeparators(
                widths, preferredWidths, rows, stretch, spacing, contentWidth_);
            if (!separators.empty()) {
                row->setColumnSeparators(std::move(separators));
            }
        }

        firstField = true;
        bool anyStretch = false;
        bool rightAligned = false;
        for (std::size_t index = 0; index < children.size(); ++index) {
            const v8::form::Item& child = *children[index];
            bool usesRowCaption = false;
            if (child.type == v8::form::ItemType::Field) {
                const bool captionOnLeft =
                    child.showTitle &&
                    child.titleLocation != v8::form::TitleLocation::None &&
                    child.titleLocation != v8::form::TitleLocation::Top &&
                    child.titleLocation != v8::form::TitleLocation::Bottom &&
                    !fieldCaption(form_, child).isEmpty();
                usesRowCaption = firstField && captionOnLeft;
                firstField = false;
            }
            captionWidth_ = usesRowCaption ? savedRowCaption : 0;
            // Бюджет контейнера: колонка-группа получает ширину своей колонки
            // и считает поля сама, полю остаётся его ширина без подписи.
            const int savedContentWidth = contentWidth_;
            const int savedEditorBudget = editorBudget_;
            if (child.type == v8::form::ItemType::Field) {
                const int label = usesRowCaption
                                      ? savedRowCaption
                                      : (usesColumnCaption(child) ? captionAdvance(child) : 0);
                editorBudget_ = std::max(v8::formui::layout::kMinFieldWidth,
                                         widths[index] - (label > 0 ? label + 4 : 0));
            } else {
                contentWidth_ = widths[index];
                editorBudget_ = 0;
            }
            QWidget* widget = buildItemWidget(child);
            contentWidth_ = savedContentWidth;
            editorBudget_ = savedEditorBudget;
            if (widget == nullptr) {
                continue;
            }
            registerWidget(child, widget);
            applyItemGeometry(widget, child);
            // Правая группа прижимается к правому краю ряда: «Суммы» подвала
            // стоят у клиента на 950 при полосе 232…950, а «Состояние ЭДО» —
            // слева (ADR-0154).
            const int childAlign = child.type == v8::form::ItemType::Group
                                       ? child.groupHorizontalAlign
                                       : -1;
            if (!rightAligned && index > 0 && childAlign == 2) {
                rowLayout->addStretch(1);
                rightAligned = true;
            }
            // При HorizontalStretch=true ширина — вес, а не размер; при
            // выключенном растяжении Width фиксирует ширину.
            const int weight = horizontalWeight(child);
            rowLayout->addWidget(widget, weight);
            // GroupVerticalAlign ставит «Отклонено» в нижнюю строку панели
            // итогов, где соседние колонки занимают две строки; у полей формы
            // из XML его заменяет VerticalAlign.  У группы VerticalAlign —
            // выравнивание содержимого, и в положение ряда оно не идёт:
            // «ГруппаСуммы5» растянута на две строки (VerticalStretch), а
            // «Отклонено» прижато к низу её содержимым (ADR-0214).
            int rowAlign = child.groupVerticalAlign;
            if (rowAlign < 0 && child.type != v8::form::ItemType::Group) {
                rowAlign = child.verticalAlign;
            }
            if (rowAlign == 2) {
                rowLayout->setAlignment(widget, Qt::AlignBottom);
            } else if (rowAlign == 1) {
                rowLayout->setAlignment(widget, Qt::AlignVCenter);
            } else if (rowAlign == 0) {
                rowLayout->setAlignment(widget, Qt::AlignTop);
            }
            anyStretch = anyStretch || weight > 0;
            hasChildren = true;
        }
        if (!anyStretch && !rightAligned) {
            rowLayout->addStretch(1);
        }
        captionWidth_ = savedRowCaption;
        if (hasChildren) {
            body->addWidget(row);
        } else {
            delete row;
        }
        return hasChildren;
    }

    const int savedCaptionWidth = captionWidth_;
    const int savedEditorBudget = editorBudget_;
    captionWidth_ = captionColumnWidth(item.children);
    // Полоса значений столбца: ширина контейнера без колонки подписей и 4 px
    // до поля.  У клиента правая колонка шапки шириной 329 px оставляет полю
    // 161 px вместо объявленных 259 (ADR-0154).
    editorBudget_ = contentWidth_ > 0
                        ? std::max(kMinFieldWidth, contentWidth_ - captionWidth_ - 4)
                        : 0;
    bool anyStretch = false;
    // Выравнивание содержимого группы по вертикали (`VerticalAlign` в XML,
    // 18-е поле узла макета): низ оставляет пустое место сверху, поэтому
    // «Отклонено» встаёт во вторую строку панели итогов.
    const bool alignBottom = item.contentVerticalAlign == 2;
    const bool alignCenter = item.contentVerticalAlign == 1;
    if (alignBottom || alignCenter) {
        body->addStretch(1);
    }
    for (const v8::form::Item& child : item.children) {
        if (!child.visible) {
            continue;
        }
        // Командная панель таблицы («Добавить», «Добавить билет», «Разбить
        // строку») — полосой над шапкой, как в 1С: в форме она лежит дочерним
        // узлом таблицы, поэтому рисуется отдельно от неё.
        if (child.type == v8::form::ItemType::Table) {
            if (QWidget* tableBar = buildTableCommandBarWidget(child)) {
                body->addWidget(tableBar);
            }
        }
        QWidget* widget = buildItemWidget(child);
        if (widget == nullptr) {
            continue;
        }
        registerWidget(child, widget);
        applyItemGeometry(widget, child);
        int weight = verticalWeight(child);
        if (weight == 0 && growsVertically(child)) {
            weight = 1;
        }
        anyStretch = anyStretch || weight > 0;
        // Выравнивание по горизонтали внутри вертикального контейнера: 1С
        // выравнивает элемент по GroupHorizontalAlign, только когда у элемента
        // есть своя ширина — ссылка «Итого» подвала (`Width` 40) прижата
        // вправо.  У группы с фоном ширины нет, и панель занимает ширину
        // своего содержимого: серая полоса итогов «Авансового отчёта» — 704 px
        // при странице 948 и стоит слева, хотя её GroupHorizontalAlign —
        // Right (ADR-0138).  Группа без растяжения с явным выравниванием тоже
        // занимает ширину содержимого: «ГруппаВалюты» шапки прижата к правому
        // краю колонки — её правый край 610 совпадает с краем поля, а кнопки
        // «Одна валюта» начинаются на 324 (снимок 8.3.27, ADR-0154).
        Qt::Alignment alignment;
        const bool autoWidthPanel = !child.backColor.empty() && child.widthUnits <= 0;
        const bool alignedPanel = child.behavior == v8::form::GroupBehavior::PopUp ||
                                  !child.backColor.empty();
        const bool alignedGroup = child.type == v8::form::ItemType::Group &&
                                  child.groupHorizontalAlign >= 0 && horizontalWeight(child) == 0;
        if (autoWidthPanel) {
            alignment = Qt::AlignLeft;
        } else if ((alignedPanel || alignedGroup) && child.groupHorizontalAlign >= 0) {
            if (child.groupHorizontalAlign == 2) {
                alignment = Qt::AlignRight;
            } else if (child.groupHorizontalAlign == 1) {
                alignment = Qt::AlignHCenter;
            } else {
                alignment = Qt::AlignLeft;
            }
        }
        body->addWidget(widget, weight, alignment);
        hasChildren = true;
    }
    captionWidth_ = savedCaptionWidth;
    editorBudget_ = savedEditorBudget;
    if (!alignBottom && (!anyStretch || alignCenter)) {
        body->addStretch(1);
    }
    return hasChildren;
}

QWidget* FormView::buildItemWidget(const v8::form::Item& item) {
    QWidget* widget = buildItemWidgetBody(item);
    // Шрифт элемента-стиля (`<Font>`) применяется к готовому контролу: у
    // подписи и поля он один, а наследуют его дочерние элементы.
    if (widget != nullptr && item.font.defined) {
        widget->setFont(itemFont(item));
    }
    return widget;
}

QWidget* FormView::buildItemWidgetBody(const v8::form::Item& item) {
    if (isServiceItem(item)) {
        return nullptr;
    }
    // Кнопки стандартных команд платформы («История изменений», «Создать»)
    // хранятся без собственного заголовка: без расшифровки команд 1С их
    // подпись — только техническое имя, и в макете она была бы мусором.
    if (item.type == v8::form::ItemType::Button && item.title.empty()) {
        return nullptr;
    }
    switch (item.type) {
    case v8::form::ItemType::Group:
        return buildGroupWidget(item);
    case v8::form::ItemType::Field:
    case v8::form::ItemType::Column:
        return buildFieldWidget(item);
    case v8::form::ItemType::Button:
        return buildButtonWidget(item);
    case v8::form::ItemType::Table:
        return buildTableWidget(item);
    case v8::form::ItemType::Decoration:
        return buildDecorationWidget(item);
    case v8::form::ItemType::AutoCommandBar:
    case v8::form::ItemType::Search:
    case v8::form::ItemType::Other:
        return nullptr;
    }
    return nullptr;
}

/// Состав подменю достраивает платформа, а не форма: в записи остаются только
/// группы-заготовки «Важное / Обычное / См. также» без команд и расширенная
/// подсказка.  Это и есть признак стандартной группы, у которой вид берётся у
/// платформы, а не из записи (ADR-0139).
bool autofilledSubmenu(const v8::form::Item& item) {
    for (const v8::form::Item& child : item.children) {
        if (child.type == v8::form::ItemType::Group && child.groupKind == 6) {
            for (const v8::form::Item& nested : child.children) {
                if (nested.type != v8::form::ItemType::Decoration) {
                    return false;
                }
            }
            continue;
        }
        if (child.type == v8::form::ItemType::Decoration) {
            continue;
        }
        return false;
    }
    return true;
}

/// Стандартная группа платформы в командной панели: подменю, состав которого
/// достраивает платформа, с известной подписью («Создать на основании»,
/// «Отчеты», «ЭДО», «Печать», «Заполнение»).
bool isStandardGroup(const v8::form::Item& item) {
    // В XML-выгрузке подменю — это `ItemType::Button` с `popup`, в двоичной
    // форме — группа с видом 1; проверка принимает оба разбора.
    const bool popup = (item.type == v8::form::ItemType::Button && item.popup) ||
                       (item.type == v8::form::ItemType::Group && item.groupKind == 1);
    return popup && !item.title.empty() && autofilledSubmenu(item) &&
           v8::formui::standardSubmenuLook(toQString(item.title)).known;
}

/// Таблица динамического списка формы: по ней превью решает, достраивает ли
/// платформа панель списка стандартными командами.  Обходятся и вложенные
/// группы — таблица списка лежит внутри страницы или группы формы.
const v8::form::Item* findDynamicListTable(const v8::form::Form& form,
                                           const std::vector<v8::form::Item>& items) {
    for (const v8::form::Item& item : items) {
        if (item.type == v8::form::ItemType::Table &&
            v8::form::isDynamicListTable(form, item)) {
            return &item;
        }
        if (const v8::form::Item* found = findDynamicListTable(form, item.children)) {
            return found;
        }
    }
    return nullptr;
}

/// У элемента есть собственные кнопки команд: так у таблицы списка
/// определяется своя командная панель с объявленными кнопками (у формы списка
/// расходных ордеров она пуста, и команды объявлены у панели формы, ADR-0204).
bool hasOwnCommandButtons(const v8::form::Item& item) {
    for (const v8::form::Item& child : item.children) {
        if (!child.visible) {
            continue;
        }
        if (child.type == v8::form::ItemType::Button) {
            return true;
        }
        // Контекстное меню — группа вида 8, и её кнопки («Изменить
        // выделенные») к кнопкам панели не относятся: двоичная форма держит
        // меню отдельным ребёнком таблицы, а выгрузка — тегом
        // `<ContextMenu>`, который в дерево не попадает.  Без пропуска панель
        // списка «БизнесРегионы» считалась своей, и платформа не достраивала
        // стандартные «Создать», «Скопировать» и значки — из базы панель
        // выходила на 166 px короче (ADR-0234).
        if (child.type == v8::form::ItemType::Group && child.groupKind == 8) {
            continue;
        }
        // Панель таблицы — узел `AutoCommandBar`, а не `Group` (в XML-выгрузке
        // она так и называется): без рекурсии в него кнопки панели не
        // считались, и форма документа из выгрузки получала команды панели
        // списка — «Создать» и «Скопировать», которых у клиента нет
        // (ADR-0207).
        if (child.type == v8::form::ItemType::Group ||
            child.type == v8::form::ItemType::AutoCommandBar) {
            if (hasOwnCommandButtons(child)) {
                return true;
            }
        }
    }
    return false;
}

QWidget* FormView::buildCommandBarWidget(const v8::form::Item& item,
                                         const v8::form::Item* table) {
    auto* bar = new v8::formui::CommandBar(previewContent_);
    int buttons = 0;
    bool hasMore = false;
    bool hasHelp = false;
    v8::formui::Button* moreButton = nullptr;
    // Группы кнопок («Добавить», «Переместить вверх/вниз») 1С раскрывает в
    // саму панель: рамки и заголовка у них нет.  Подменю («Создать на
    // основании», «ЭДО», «Печать») рисуется выпадающей кнопкой с заголовком, а
    // состав его команд платформа достраивает на ходу — в форме лежат только
    // группы-заготовки, поэтому обход вложенный, а не по прямым детям.
    // Пиктограмма кнопки: растровая картинка конфигурации, иначе — значок
    // палитры по подписи и имени команды (ADR-0136).
    const auto applyIcon = [this](v8::formui::Button* button, const v8::form::Item& source) {
        const QPixmap picture = itemPicture(source);
        if (!picture.isNull()) {
            button->setPixmap(picture);
        } else {
            button->setGlyph(buttonGlyph(source));
        }
    };
    // Панель списка платформа достраивает сама: «Создать», «Скопировать»,
    // «Дополнительные сведения» и «Органайзер» в записи формы не объявлены, а
    // у клиента 8.3.27 стоят на панели списка (замер ADR-0204).  Панелью
    // списка считается панель таблицы динамического списка и панель самой
    // формы, когда у таблицы своей панели с кнопками нет.
    const v8::form::Item* listTable = findDynamicListTable(form_, form_.items);
    const bool listPanel =
        table != nullptr
            ? v8::form::isDynamicListTable(form_, *table)
            : (listTable != nullptr && !hasOwnCommandButtons(*listTable));
    const bool platformFilledPanel =
        listPanel && v8::formui::panelAutofills(item.hasAutofill, item.autofill);
    // Объявленная группа глобальных команд: платформа наполняет её сама, и
    // «Дополнительные сведения» стоят на её месте, а не в начале панели.
    bool globalGroupDeclared = false;
    for (const v8::form::Item& child : item.children) {
        if (child.type == v8::form::ItemType::Group &&
            child.commandSource == u"FormCommandPanelGlobalCommands" &&
            !hasOwnCommandButtons(child)) {
            globalGroupDeclared = true;
        }
    }
    // Состав меню «Еще» собирается в том же обходе, что и кнопки: платформа
    // перечисляет в нём *все* команды панели, а не только спрятанные — у
    // клиента 8.3.27 в меню панели формы документа стоят и «Провести и
    // закрыть», и спрятанные «Отчеты», а в меню панели таблицы и «Добавить»
    // (ADR-0213).  Порядок, подписи, сочетания клавиш и разделители групп
    // сняты с окна клиента; у панели списка состав другой — весь набор
    // стандартных команд (ADR-0204).
    const bool ownFormPanelMenu = table == nullptr && !platformFilledPanel;
    std::vector<v8::formui::MenuItem> menuEntries;
    if (ownFormPanelMenu) {
        menuEntries =
            v8::formui::standardFormPanelMenuLeading(form_.object.kind == u"Document");
    }
    // Пункт после группы с источником команд платформа отделяет разделителем
    // («ЭДО» после «Дополнительных сведений», «Разбить строку» после
    // стандартных команд таблицы), а внутри группы линию ставит перед её
    // первой командой (ADR-0213).
    bool separatorBeforeNext = false;
    const auto addMenuEntry = [&](v8::formui::MenuItem entry) {
        if (entry.title.isEmpty()) {
            return;
        }
        if (separatorBeforeNext && !menuEntries.empty()) {
            entry.separatorBefore = true;
        }
        separatorBeforeNext = false;
        menuEntries.push_back(std::move(entry));
    };
    // Пиктограмма пункта меню повторяет записанную картинку кнопки и видимую
    // стандартную команду; у команд без картинки колонка остаётся пустой, как
    // у клиента («Добавить билет», «Заполнить…», «Найти:», ADR-0213).
    const auto menuEntry = [](const v8::form::Item& source) {
        v8::formui::MenuItem entry;
        entry.title = toQString(source.title);
        if (!source.picture.empty() ||
            source.commandName.find(u"StandardCommand.") != std::u16string::npos) {
            const v8::formui::Glyph glyph = buttonGlyph(source);
            entry.glyph =
                glyph == v8::formui::Glyph::More ? v8::formui::Glyph::None : glyph;
        }
        entry.shortcut = toQString(source.shortcut);
        if (entry.shortcut.isEmpty()) {
            entry.shortcut =
                v8::formui::platformCommandShortcut(toQString(source.commandName));
        }
        return entry;
    };
    const auto addStandardButton = [&](const v8::formui::StandardPanelCommand& command) {
        auto* button = new v8::formui::Button(command.textOnly ? command.title : QString(), bar);
        button->setKind(v8::formui::Button::Kind::Normal);
        button->setToolTip(command.title);
        if (command.glyph != v8::formui::Glyph::None) {
            button->setGlyph(command.glyph);
        }
        if (command.textOnly) {
            // «Создать» у клиента 8.3.27 — подписью в 77 px, поля по 15, как
            // у кнопки по умолчанию (ADR-0204).
            button->setPadding(15);
        } else {
            button->setIconOnly(true);
            button->setMinimumWidth(command.width);
            button->setMaximumWidth(command.width);
        }
        if (command.popup) {
            button->setDropDown(true);
        }
        bar->addButton(button, false);
        ++buttons;
    };
    if (platformFilledPanel) {
        for (const v8::formui::StandardPanelCommand& command :
             v8::formui::standardPanelLeadingCommands(globalGroupDeclared)) {
            addStandardButton(command);
        }
    }
    std::function<void(const v8::form::Item&)> addChild =
        [&](const v8::form::Item& child) {
            if (!child.visible) {
                return;
            }
            if (child.type == v8::form::ItemType::Group &&
                child.commandSource == u"FormCommandPanelGlobalCommands" &&
                !hasOwnCommandButtons(child)) {
                // Группа объявляет источник команд, а состав достраивает
                // платформа: на её месте стоит «Дополнительные сведения».
                // Форма документа объявляет группу между «Создать на
                // основании» и «ЭДО», и у клиента 8.3.27 они стоят там же,
                // отделённые зазором 20 px (кладка 8.3.27: 472…513 «Создать
                // на основании», 534…563 «Дополнительные сведения», 584…660
                // «ЭДО»; ADR-0204, ADR-0207).
                if (buttons > 0) {
                    bar->addSpacing(v8::formui::kStandardGroupExtraGap);
                }
                addStandardButton(v8::formui::standardPanelGlobalCommand());
                {
                    // В меню на месте группы стоит «Дополнительные сведения»,
                    // а следующий пункт платформа отделяет разделителем — как
                    // в меню панели списка и панели формы документа (ADR-0204,
                    // ADR-0213).
                    const v8::formui::StandardPanelCommand global =
                        v8::formui::standardPanelGlobalCommand();
                    v8::formui::MenuItem entry;
                    entry.title = global.title;
                    entry.glyph = global.glyph;
                    entry.separatorBefore = !menuEntries.empty();
                    if (!entry.title.isEmpty()) {
                        menuEntries.push_back(std::move(entry));
                    }
                    separatorBeforeNext = true;
                }
                return;
            }
            if (child.type == v8::form::ItemType::Group && table != nullptr &&
                !child.commandSource.empty() &&
                child.commandSource == std::u16string(u"Item.") + table->name) {
                // Группа объявляет источник команд таблицы
                // (`<CommandSource>Item.<Таблица></CommandSource>`): в меню
                // платформа раскрывает стандартные команды на её месте, а
                // объявленные внутри кнопки («Переместить вверх/вниз») идут
                // следом отдельной группой (ADR-0213).
                bool first = true;
                for (v8::formui::MenuItem entry : v8::formui::standardTableMenuItems()) {
                    if (first && !menuEntries.empty()) {
                        entry.separatorBefore = true;
                    }
                    first = false;
                    addMenuEntry(std::move(entry));
                }
                for (const v8::form::Item& nested : child.children) {
                    addChild(nested);
                }
                separatorBeforeNext = true;
                return;
            }
            if (child.type == v8::form::ItemType::Group && child.groupKind == 6) {
                // `<Representation>Compact</Representation>` — кнопки группы
                // платформа рисует пиктограммами без подписи и вплотную: так в
                // панели таблицы выглядят стрелки «Переместить вверх/вниз»
                // (472…531 окна 8.3.27 — две кнопки по 30 px без зазора, в
                // подписи у них только подсказки) (ADR-0150).
                if (v8::formui::layout::isCompactButtonGroup(child)) {
                    auto* cluster = new QWidget(bar);
                    auto* row = new QHBoxLayout(cluster);
                    row->setContentsMargins(0, 0, 0, 0);
                    row->setSpacing(0);
                    std::vector<std::pair<const v8::form::Item*, v8::formui::Button*>> made;
                    for (const v8::form::Item& nested : child.children) {
                        if (!nested.visible || nested.type != v8::form::ItemType::Button) {
                            continue;
                        }
                        auto* button = new v8::formui::Button(QString(), cluster);
                        button->setKind(v8::formui::Button::Kind::Normal);
                        button->setToolTip(toQString(nested.title));
                        applyIcon(button, nested);
                        button->setIconOnly(true);
                        button->setMinimumWidth(30);
                        button->setMaximumWidth(30);
                        row->addWidget(button);
                        ++buttons;
                        {
                            // Кнопки компактной группы попадают в меню своими
                            // подписями: «Переместить вверх/вниз» панели
                            // таблицы стоят там отдельной группой с
                            // разделителем (ADR-0213).
                            v8::formui::MenuItem entry = menuEntry(nested);
                            if (made.empty() && !menuEntries.empty()) {
                                entry.separatorBefore = true;
                            }
                            addMenuEntry(std::move(entry));
                        }
                        made.emplace_back(&nested, button);
                    }
                    if (row->count() == 0) {
                        delete cluster;
                        return;
                    }
                    for (const auto& [nested, button] : made) {
                        registerWidget(*nested, button);
                    }
                    bar->addWidget(cluster);
                    return;
                }
                for (const v8::form::Item& nested : child.children) {
                    addChild(nested);
                }
                return;
            }
            if (child.type == v8::form::ItemType::Group && child.groupKind == 1 &&
                !child.title.empty()) {
                // Подменю с картинкой 1С рисует пиктограммой вместе с галочкой
                // списка, а подпись оставляет в подсказке; подменю без картинки
                // остаётся подписью (ADR-0135).
                //
                // Состав стандартных групп («Создать на основании», «Печать»,
                // «Отчеты», «Заполнение») платформа достраивает на ходу, а вид
                // берёт частью у себя, частью из записи формы — см.
                // `formui::standardSubmenuLook` (ADR-0139, ADR-0207).
                const v8::formui::StandardSubmenu standard =
                    autofilledSubmenu(child)
                        ? v8::formui::standardSubmenuLook(toQString(child.title))
                        : v8::formui::StandardSubmenu{};
                // `Representation` решает вид: `Picture` — без подписи,
                // `PictureAndText` и `Auto` — с подписью, как у платформы
                // (ADR-0148).  У «Заполнения» платформа рисует пиктограмму без
                // подписи со стрелкой: у клиента 8.3.27 кнопка занимает
                // 871…912 (42 px), хотя тега `Representation` в записи нет
                // (ADR-0207).  «Отчеты» наоборот: платформа уважает запись —
                // в форме документа она объявляет `PictureAndText` и у клиента
                // занимает 770…861 (92 px), а в форме списка объявляет
                // `Picture` и занимает 42 px со стрелкой (ADR-0204, ADR-0207).
                const bool iconOnly = child.buttonRepresentation == u"Picture" ||
                                      standard.pictureOnly;
                // Пиктограмма стандартной группы: у «Создать на основании»,
                // «ЭДО» и «Печати» платформенная, у «Отчетов» и «Заполнения» —
                // картинка записи формы (`CommonPicture.Отчеты`,
                // `CommonPicture.ЗаполнитьФорму`); у клиента они же и нарисованы
                // (ADR-0207).
                const auto paintIcon = [&](v8::formui::Button* button) {
                    const bool platform = standard.known &&
                                          standard.glyph != v8::formui::Glyph::None &&
                                          !standard.useRecordPicture;
                    if (platform) {
                        button->setGlyph(standard.glyph);
                    } else {
                        applyIcon(button, child);
                    }
                };
                const bool hasIcon =
                    standard.known ? (standard.useRecordPicture || !child.picture.empty() ||
                                      standard.glyph != v8::formui::Glyph::None)
                                   : v8::formui::layout::showsPicture(child);
                auto* submenu = new v8::formui::Button(
                    iconOnly ? QString() : toQString(child.title), bar);
                submenu->setKind(v8::formui::Button::Kind::Normal);
                submenu->setToolTip(toQString(child.title));
                submenu->setDropDown(true);
                if (iconOnly) {
                    paintIcon(submenu);
                    submenu->setIconOnly(true);
                    // Пиктограмма со стрелкой подменю — 42 px у клиента
                    // («Создать на основании» 472…513, «Заполнить» 871…912).
                    const int width = 42;
                    submenu->setMinimumWidth(width);
                    submenu->setMaximumWidth(width);
                } else {
                    if (hasIcon) {
                        paintIcon(submenu);
                    }
                    // Поля подписи 1С берёт по виду кнопки: подпись со
                    // стрелкой — по 11 px на сторону, как у «Еще» в окне 8.3.27
                    // (61 px при подписи 27 и 12 px под стрелку, ADR-0164),
                    // плюс пиктограмма 16 и зазор 4, если она есть.  У клиента
                    // 8.3.27 «ЭДО» (advance 29) занимает 77 px, «Печать»
                    // (43) — 91, то есть advance + 2·8 + 16 + 4 + 12
                    // (ADR-0164).  Подпись без пиктограммы («Заполнить в
                    // строках» в панели «Прочих расходов») в выгрузке — кнопка
                    // с `popup` и теми же 11 px, поэтому группа вида 1 и
                    // `Popup` дают одну ширину (ADR-0215).
                    submenu->setPadding(hasIcon ? 8 : 11);
                }
                // Пункт меню: платформа перечисляет подменю вместе с
                // остальными командами панели.  Группы заполнения («Заполнение»,
                // «Заполнить в строках») в меню не выводятся, пока ни одна их
                // команда недоступна (ADR-0213).
                if (!isFillGroup(child)) {
                    v8::formui::MenuItem entry = menuEntry(child);
                    if (standard.known &&
                        standard.glyph != v8::formui::Glyph::None &&
                        !standard.useRecordPicture) {
                        entry.glyph = standard.glyph;
                    }
                    entry.submenu = true;
                    addMenuEntry(std::move(entry));
                }
                registerWidget(child, submenu);
                bar->addButton(submenu, false);
                ++buttons;
                return;
            }
            if (child.type != v8::form::ItemType::Button || child.title.empty()) {
                return;
            }
            // Стандартная команда «Справка» на панели не выводится: у
            // платформы её место занимает кнопка «?» справа, а запись лишь
            // объявляет команду Help.  Имя кнопки зависит от панели: у самой
            // формы это `ФормаСправка`, у панели таблицы списка —
            // `СписокСправка`; без правила в панели стояла текстовая кнопка с
            // техническим именем (ADR-0204, ADR-0207).  `hasHelp` не ставим:
            // «?» панель добавляет сама, как у клиента.
            const auto endsWithHelp = [](const std::u16string& text) {
                constexpr std::u16string_view suffix = u"Справка";
                return text.size() >= suffix.size() &&
                       text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
            };
            if (child.title == u"ФормаСправка" || child.name == u"ФормаСправка" ||
                child.title == u"Справка" || endsWithHelp(child.name) ||
                child.commandName.find(u"StandardCommand.Help") != std::u16string::npos) {
                return;
            }
            if (child.popup && child.title == u"Еще") {
                hasMore = true;
                // «Справка» живёт внутри «Еще» — тогда отдельная кнопка «?»
                // не нужна, как в форме элемента справочника 1С.
                for (const v8::form::Item& submenu : child.children) {
                    if (submenu.title == u"Справка" ||
                        submenu.commandName.find(u"Help") != std::u16string::npos) {
                        hasHelp = true;
                    }
                }
            }
            if (child.title == u"?" || child.title == u"Справка" ||
                child.commandName.find(u"Help") != std::u16string::npos) {
                hasHelp = true;
            }
            // Команда с `<LocationInCommandBar>InAdditionalSubmenu</...>` в 1С
            // не стоит на панели, а прячется в «Еще»: «Проверить контрагентов»
            // в форме авансового отчёта.  В меню она стоит на своём месте —
            // сразу после «Отчетов» (ADR-0213).
            if (child.locationInCommandBar == u"InAdditionalSubmenu") {
                addMenuEntry(menuEntry(child));
                return;
            }
            auto* button = new v8::formui::Button(toQString(child.title), bar);
            // Кнопки командной панели 1С рисует с рамкой; жёлтая подсветка —
            // только у кнопки по умолчанию (`DefaultButton` в записи формы).
            button->setKind(child.defaultButton ? v8::formui::Button::Kind::Primary
                                                : v8::formui::Button::Kind::Normal);
            button->setToolTip(toQString(child.title));
            // `Representation=Picture` — кнопка-пиктограмма («Записать»,
            // «Провести»).  Подменю с картинкой 1С тоже рисует пиктограммой
            // («Печать», «Отчеты», «Заполнение»), а `Representation=Text`
            // оставляет подписью: так во двоичной форме записано «Создать на
            // основании» (ADR-0135).
            //
            // У стандартных групп вид задаёт платформа, а не запись формы: у
            // «Отчетов» — список, у «Заполнения» — зелёный плюс, у «Печати» —
            // принтер, у «Создать на основании» — документ с зелёным плюсом
            // (ADR-0139, ADR-0148).
            const v8::formui::StandardSubmenu standard =
                child.popup && autofilledSubmenu(child)
                    ? v8::formui::standardSubmenuLook(toQString(child.title))
                    : v8::formui::StandardSubmenu{};
            // `Representation` решает вид подменю: `Picture` — пиктограмма без
            // подписи («Создать на основании» в форме авансового отчёта), а
            // `Auto` в 1С — пиктограмма с подписью: так в окне платформы
            // выглядят «ЭДО» и «Печать» (ADR-0148).
            const bool popupIcon = child.popup && child.buttonRepresentation == u"Picture";
            // «Заполнение» платформа рисует пиктограммой без подписи, хотя
            // тега `Representation` в записи нет: у клиента 8.3.27 кнопка
            // занимает 871…912 — 42 px со стрелкой (ADR-0207).
            const bool platformPictureOnly = child.popup && standard.pictureOnly;
            const bool autoIcon = v8::formui::layout::isAutoIconButton(child);
            const bool iconOnly = (child.buttonRepresentation == u"Picture" &&
                                   !child.popup && !child.defaultButton) ||
                                  autoIcon || popupIcon || platformPictureOnly;
            const bool pictureAndText =
                !iconOnly &&
                ((!child.popup && child.buttonRepresentation == u"PictureAndText") ||
                 (child.popup && !popupIcon &&
                  (standard.useRecordPicture || !child.picture.empty() ||
                   (standard.known && standard.glyph != v8::formui::Glyph::None))));
            // Пиктограмма: платформенная у «Создать на основании», «ЭДО» и
            // «Печати», картинка записи у «Отчетов» и «Заполнения» — у клиента
            // нарисованы именно они (ADR-0207).
            const auto paintPopupIcon = [&](v8::formui::Button* target) {
                const bool platform = standard.known &&
                                      standard.glyph != v8::formui::Glyph::None &&
                                      !standard.useRecordPicture;
                if (platform) {
                    target->setGlyph(standard.glyph);
                } else {
                    applyIcon(target, child);
                }
            };
            if (iconOnly) {
                paintPopupIcon(button);
                button->setIconOnly(true);
                // Стрелка меню у подменю остаётся всегда: у клиента 8.3.27
                // «Создать на основании» 472…513 и «Заполнить» 871…912
                // нарисованы со стрелкой, оба по 42 px (ADR-0207).
                button->setDropDown(child.popup);
                const int iconWidth = child.popup ? 42 : 30;
                button->setMinimumWidth(iconWidth);
                button->setMaximumWidth(iconWidth);
            } else {
                button->setDropDown(child.popup);
                // Поля подписи кнопки платформа берёт по виду кнопки, а не
                // одним числом на панель.  Замер рамок клиента 8.3.27 при
                // 100 %: «Провести и закрыть» 224…385 (161 px) при подписи
                // 131 — поля по 15; «Еще» 861…921 (61) при подписи 27, то
                // есть 11 плюс 12 под стрелку подменю; «ЭДО» 584…660 (77) и
                // «Печать» 670…760 (91) при 29 и 43 — поля по 8 плюс
                // пиктограмма 16 и зазор 4.  Прежние 12 px на все кнопки
                // растягивали «ЭДО» и «Печать» на 7–8 px и сужали кнопку по
                // умолчанию на 7 (ADR-0164).
                if (pictureAndText) {
                    button->setPadding(8);
                } else if (child.defaultButton) {
                    button->setPadding(15);
                } else if (child.popup) {
                    button->setPadding(11);
                } else if (table != nullptr) {
                    // Панель таблицы: у клиента 8.3.27 подпись 56 px занимает
                    // кнопку 84 («Добавить»), 93 — 121 («Добавить билет»),
                    // 280 — 308 («Заполнить полученными авансами и
                    // билетами»), то есть поля по 14, а не по 12: прежние 12
                    // давали 80, 117 и 304 (замер, ADR-0210).
                    button->setPadding(14);
                } else {
                    button->setPadding(12);
                }
                if (pictureAndText) {
                    paintPopupIcon(button);
                }
                // Ширину кнопки задаёт `sizeHint` (`minimumSizeHint` у кнопки
                // — тот же `sizeHint`): отдельный минимум перебивал бы поля и
                // возвращал прежнюю ширину.
            }
            // Пункт меню «Еще»: платформа перечисляет и видимые кнопки панели.
            // Подменю получает треугольник; группы заполнения («Заполнение»,
            // «Заполнить в строках») платформа в меню не выводит, пока ни одна
            // их команда недоступна (ADR-0213).
            if (!(child.popup && isFillGroup(child))) {
                v8::formui::MenuItem entry = menuEntry(child);
                if (child.popup) {
                    if (standard.known && standard.glyph != v8::formui::Glyph::None &&
                        !standard.useRecordPicture) {
                        entry.glyph = standard.glyph;
                    }
                    entry.submenu = true;
                }
                addMenuEntry(std::move(entry));
            }
            registerWidget(child, button);
            bar->addButton(button, false);
            if (child.popup && child.title == u"Еще") {
                moreButton = button;
            }
            ++buttons;
        };
    // Панель команд самой формы идёт вплотную к кромке листа: у клиента
    // 8.3.27 кнопка по умолчанию занимает 224…385 при листе с 224, а «?» —
    // 931…960 при кромке 960.  Панель таблицы стоит внутри страницы и
    // сохраняет поле 3 px (ADR-0163).
    if (table != nullptr) {
        bar->setContentMargins(3, 1, 3, 1);
    }
    // Панель идёт в порядке записи формы — и собственные кнопки, и стандартные
    // группы.  Прежнее правило ставило стандартные группы формы документа
    // после собственных и сортировало их «по рангу платформы»: порядок сняли с
    // кнопки, которую приняли за «Отчеты», а это «Дополнительные сведения»
    // объявленной группы глобальных команд.  По кладке 8.3.27 (окно 1400×900,
    // форма документа авансового отчёта) порядок такой же, как в записи:
    // «Создать на основании» 472…513, «Дополнительные сведения» 534…563, «ЭДО»
    // 584…660, «Печать» 670…760, «Отчеты» 770…861, «Заполнить» 871…912
    // (ADR-0207).  Зазор 20 px перед группой глобальных команд и перед «ЭДО»
    // платформа делает сама — см. `kStandardGroupExtraGap` и
    // `StandardSubmenu::extraGapBefore` (ADR-0204, ADR-0207).
    for (const v8::form::Item& child : item.children) {
        if (const int extra = v8::formui::standardSubmenuLook(toQString(child.title))
                                  .extraGapBefore;
            extra > 0 && buttons > 0 && isStandardGroup(child)) {
            bar->addSpacing(extra);
        }
        addChild(child);
    }
    // Хвост меню панели формы — стандартные команды, которых в записи нет:
    // «Органайзер», «Изменить состав дополнительных реквизитов», «Присоединить
    // файлы», «Файлы», «Изменить форму…», «Справка» (ADR-0213).
    if (ownFormPanelMenu) {
        for (v8::formui::MenuItem entry : v8::formui::standardFormPanelMenuTrailing()) {
            menuEntries.push_back(std::move(entry));
        }
    }
    if (platformFilledPanel) {
        // «Органайзер» платформа ставит последней стандартной кнопкой: она
        // стоит после собственных кнопок формы, но перед строкой поиска и
        // «Еще» — 698…739 окна 8.3.27 (ADR-0204).
        addStandardButton(v8::formui::standardPanelTrailingCommand());
    }
    // «Дополнения» таблицы стоят справа от кнопок и левее «Еще»: строка
    // поиска с очисткой и кнопка управления поиском (лупа с подменю).  Какие
    // из них рисует панель, решает `commandBarSearchAdditions`: у «Прочих
    // расходов» форма объявила панель с `<Autofill>false</Autofill>`, и у
    // клиента 8.3.27 на странице «Расходы» есть только поле — оно дополнение
    // самой панели, а лупы от таблицы нет (замер, ADR-0211).  Размеры по
    // рамкам клиента 8.3.27 при 100 % (страницы «Расходы» и «Закупки» формы
    // документа, форма списка): поле 570…827 — 258 px, лупа 838…879 — 42 px
    // (пиктограмма со стрелкой подменю), «Еще» 889…949 — 61 px.  Зазоры: после
    // поля 10 px, между лупой и «Еще» — обычные 9 px панели.  Прежние 248, 36,
    // 15 и 20 (ADR-0148) были сняты на глаз.
    const v8::formui::layout::SearchAdditions additions =
        v8::formui::layout::commandBarSearchAdditions(item, table);
    const bool tableExtras = additions.searchString || additions.searchControl;
    if (buttons == 0 && !tableExtras) {
        delete bar;
        return nullptr;
    }
    // Правая часть панели 1С: «Еще» и «?».  Стандартные команды платформы
    // (обновить, справка) в XML не перечислены — их добавляет платформа.
    // Если форма уже описала «Еще»/«Справку», второй раз не добавляем.
    bar->addStretch();
    if (additions.searchString) {
        auto* search = new v8::formui::LineEdit(bar);
        search->setPlaceholderText(QStringLiteral("Поиск (Ctrl+F)"));
        search->setClearButtonEnabled(true);
        search->setFixedWidth(258);
        search->setToolTip(QStringLiteral("Поиск (Ctrl+F)"));
        bar->addWidget(search);
    }
    if (additions.searchControl) {
        if (additions.searchString) {
            // Зазор между полем и лупой у клиента 10 px при обычных 9 у
            // панели, поэтому добавляется 1 px.
            bar->addSpacing(1);
        }
        auto* control = new v8::formui::Button(QString(), bar);
        control->setKind(v8::formui::Button::Kind::Normal);
        control->setGlyph(v8::formui::Glyph::Search);
        control->setIconOnly(true);
        control->setDropDown(true);
        control->setMinimumWidth(42);
        control->setMaximumWidth(42);
        control->setToolTip(QStringLiteral("Управление поиском"));
        bar->addButton(control, false);
    }
    if (!hasMore) {
        if (additions.searchString && !additions.searchControl) {
            // Поле без лупы отделено от «Еще» теми же 10 px.
            bar->addSpacing(1);
        }
        auto* more = new v8::formui::Button(QStringLiteral("Еще"), bar);
        more->setKind(v8::formui::Button::Kind::Normal);
        more->setDropDown(true);
        // «Еще» у клиента 8.3.27 занимает 861…921, то есть 61 px при
        // подписи 27: поля по 11 и 12 под стрелку (ADR-0164).
        more->setPadding(11);
        more->setMinimumWidth(58);
        more->setToolTip(QStringLiteral("Дополнительные команды"));
        bar->addButton(more, false);
        moreButton = more;
    }
    // «?» есть у панели формы и у панели списка: у формы документа панель
    // таблицы его не выводит — справка живёт в «Еще» (ADR-0150), а у клиента
    // 8.3.27 в форме списка авансовых отчетов «?» стоит и на панели таблицы
    // (1348…1378, ADR-0204).
    if (!hasHelp && (table == nullptr || platformFilledPanel)) {
        auto* help = new v8::formui::Button(QStringLiteral("?"), bar);
        help->setKind(v8::formui::Button::Kind::Normal);
        // «?» у клиента 8.3.27 — 30 px (931…960), как пиктограммная кнопка.
        help->setMinimumWidth(30);
        help->setMaximumWidth(30);
        help->setToolTip(QStringLiteral("Справка"));
        bar->addButton(help, false);
    }
    // Панель уносит в «Еще» команды, которым не хватило места (ADR-0150):
    // у платформы в окне 981 px панель таблицы показывает четыре команды, а
    // «Заполнить полученными авансами и билетами» уходит в подменю.
    bar->setOverflowButton(moreButton);
    // Щелчок по «Еще» раскрывает меню.  У панели списка платформа перечисляет
    // весь набор стандартных команд (ADR-0204), у панели формы и панели
    // таблицы — все команды панели в порядке записи: они собраны в
    // `menuEntries` тем же обходом, что и кнопки (ADR-0213).  Если у панели
    // объявленных команд нет (галерея контролов), остаются спрятанные —
    // `overflowCommands()`.
    if (moreButton != nullptr) {
        previewMenuButtons_.push_back(moreButton);
        const bool standardMenu = platformFilledPanel;
        QObject::connect(moreButton, &QAbstractButton::clicked, bar,
                         [this, bar, moreButton, standardMenu,
                          entries = std::move(menuEntries)] {
            std::vector<v8::formui::MenuItem> items;
            if (standardMenu) {
                items = v8::formui::standardPanelMenuItems();
            } else if (!entries.empty()) {
                items = entries;
            } else {
                for (const v8::formui::OverflowCommand& command :
                     bar->overflowCommands()) {
                    v8::formui::MenuItem entry;
                    entry.title = command.title;
                    entry.glyph = command.glyph;
                    if (entry.title.isEmpty()) {
                        continue;
                    }
                    items.push_back(entry);
                }
            }
            showCommandBarMenu(moreButton, std::move(items));
        });
    }
    return bar;
}

void FormView::showCommandBarMenu(v8::formui::Button* anchor,
                                  std::vector<v8::formui::MenuItem> items) {
    if (anchor == nullptr || items.empty()) {
        return;
    }
    if (previewMenu_ != nullptr) {
        delete previewMenu_;
        previewMenu_ = nullptr;
    }
    auto* menu = new v8::formui::MenuPopup(this);
    menu->setAttribute(Qt::WA_DeleteOnClose, true);
    QObject::connect(menu, &QObject::destroyed, this, [this] { previewMenu_ = nullptr; });
    menu->setItems(std::move(items));
    previewMenu_ = menu;
    menu->popupAt(anchor);
}

bool FormView::openPreviewMenu(const QString& label) {
    // У формы бывает несколько панелей с одной и той же подписью кнопки
    // (панель самой формы и панели таблиц на страницах), поэтому к подписи
    // можно добавить номер по порядку: «Еще[2]» — вторая такая кнопка.
    QString text = label;
    int wanted = 1;
    const int bracket = label.lastIndexOf(QLatin1Char('['));
    if (bracket > 0 && label.endsWith(QLatin1Char(']'))) {
        bool ok = false;
        const int index = label.mid(bracket + 1, label.size() - bracket - 2).toInt(&ok);
        if (ok && index > 0) {
            wanted = index;
            text = label.left(bracket);
        }
    }
    int seen = 0;
    for (v8::formui::Button* button : previewMenuButtons_) {
        if (button == nullptr || button->text() != text) {
            continue;
        }
        ++seen;
        if (seen != wanted) {
            continue;
        }
        button->click();
        return previewMenu_ != nullptr;
    }
    return false;
}

QPixmap FormView::grabPreviewMenu() const {
    return previewMenu_ != nullptr ? previewMenu_->grab() : QPixmap();
}

QString FormView::previewMenuDump() const {
    if (previewMenu_ == nullptr) {
        return QString();
    }
    // Таблица строк меню — для сверки метрик со снимком платформы: подпись,
    // сочетание клавиш, вид пункта (обычный, подменю, выключенный, первый в
    // группе) и рамка строки в координатах меню.
    QString text = QStringLiteral("menu\titem\tkind\tx\ty\tw\th\n");
    const auto& items = previewMenu_->items();
    for (int index = 0; index < int(items.size()); ++index) {
        const QRect rect = previewMenu_->itemRect(index);
        if (!rect.isValid()) {
            continue;
        }
        const v8::formui::MenuItem& item = items[std::size_t(index)];
        QString kind = QStringLiteral("пункт");
        if (!item.enabled) {
            kind = QStringLiteral("выключен");
        } else if (item.submenu) {
            kind = QStringLiteral("подменю");
        }
        if (item.separatorBefore) {
            kind += QStringLiteral(", после разделителя");
        }
        text += item.title + QLatin1Char('\t') + item.shortcut + QLatin1Char('\t') + kind +
                QLatin1Char('\t') + QString::number(rect.x()) + QLatin1Char('\t') +
                QString::number(rect.y()) + QLatin1Char('\t') +
                QString::number(rect.width()) + QLatin1Char('\t') +
                QString::number(rect.height()) + QLatin1Char('\n');
    }
    return text;
}

QWidget* FormView::buildGroupWidget(const v8::form::Item& item) {
    if (item.behavior == v8::form::GroupBehavior::PopUp) {
        return buildPopupGroupWidget(item);
    }
    if (isPages(item)) {
        if (!item.pagesAsTabs) {
            // Страницы без закладок — колода: платформа показывает только
            // текущую страницу, ленты закладок нет.  В определении формы
            // текущая страница не хранится, поэтому превью берёт первую
            // видимую — так платформа открывает форму без программного
            // переключения.
            const v8::form::Item* page = nullptr;
            for (const v8::form::Item& candidate : item.children) {
                if (!candidate.visible || isServiceItem(candidate)) {
                    continue;
                }
                page = &candidate;
                break;
            }
            if (page == nullptr) {
                return nullptr;
            }
            auto* container = new QWidget(previewContent_);
            auto* pageLayout = new QVBoxLayout(container);
            pageLayout->setContentsMargins(0, 0, 0, 0);
            pageLayout->setSpacing(v8::formui::style::kRowGap);
            // Ориентация страницы (`<Group>` у тега Page) решает, стоит ли
            // содержимое в строку: у «Страницы заказ» флажок, ссылка на заказ
            // и «Закрыть заказ» идут одной строкой, как в клиенте.
            layoutGroupChildren(*page, pageLayout);
            return container;
        }
        auto* tabs = new v8::formui::TabWidget(previewContent_);
        // Закладки не сжимаются ниже минимума своей страницы: иначе шапка
        // формы сжимается, и правая колонка наезжает на левую.
        tabs->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
        for (const v8::form::Item& page : item.children) {
            // Расширенная подсказка страниц — декорация рядом со страницами,
            // а не закладка: без фильтра в полосе появляется
            // «ГруппаСтраницыРасширеннаяПодсказка».
            if (!page.visible || isServiceItem(page)) {
                continue;
            }
            auto* pageWidget = new QWidget(tabs);
            pageWidget->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
            auto* pageLayout = new QVBoxLayout(pageWidget);
            // Поля страницы: платформа держит первую строку в 8 px под лентой
            // закладок (252 -> 260, снимок 8.3.27) и столько же слева.
            pageLayout->setContentsMargins(v8::formui::style::kPageInset,
                                           v8::formui::style::kPageInset,
                                           v8::formui::style::kPageInset,
                                           v8::formui::style::kPageInset);
            pageLayout->setSpacing(v8::formui::style::kRowGap);
            // Ширина содержимого страницы — как у клиента (718 px): колонки
            // шапки ужимаются в неё, а не задают ширину поверхности.
            const int savedContentWidth = contentWidth_;
            contentWidth_ = v8::formui::layout::kPageContentWidth;
            addItemsToLayout(pageLayout, page.children);
            contentWidth_ = savedContentWidth;
            // Таблица внутри страницы забирает свободную высоту; если её нет,
            // страница прижимает содержимое к верху, как в 1С.
            const bool pageGrows =
                std::any_of(page.children.begin(), page.children.end(),
                            [](const v8::form::Item& child) {
                                return v8::formui::layout::growsVertically(child);
                            });
            if (!pageGrows) {
                pageLayout->addStretch(1);
            }
            const QString pageTitle =
                !page.title.empty() ? toQString(page.title)
                                    : (!page.name.empty() ? toQString(page.name)
                                                          : QStringLiteral("Страница"));
            tabs->addTab(pageWidget, pageTitle);
        }
        if (tabs->count() == 0) {
            delete tabs;
            return nullptr;
        }
        formPages_ = tabs;
        connect(tabs, &QTabWidget::currentChanged, this,
                [this](int index) { activePage_ = index; });
        if (activePage_ >= 0 && activePage_ < tabs->count()) {
            tabs->setCurrentIndex(activePage_);
        }
        return tabs;
    }

    if (isCommandBar(item)) {
        return buildCommandBarWidget(item);
    }

    // Обычная группа: рамка 1С, заголовок на линии рамки и содержимое.
    const QString groupTitle = item.showTitle ? toQString(item.title) : QString();
    auto* group = new v8::formui::Group(groupTitle, previewContent_);
    group->setBackground(styleTokenColor(item.backColor));
    group->setFrameVisible(item.representation != v8::form::GroupRepresentation::None);
    group->setTitleVisible(item.showTitle && !item.title.empty());
    group->setCollapsible(item.hasBehavior && item.behavior == v8::form::GroupBehavior::Collapsible);
    group->setCollapsed(item.collapsed);
    QVBoxLayout* body = group->contentLayout();
    body->setSpacing(v8::formui::style::kRowGap);

    bool hasChildren = false;
    if (item.heightUnits > 0) {
        // Прокручиваемая группа: в 1С размер контейнера ограничивает вложенные
        // элементы.  Формат формы не хранит отдельного признака прокрутки
        // группы, поэтому прокрутку даёт явная высота Height — так же, как
        // платформа ограничивает группу по высоте.
        auto* scroller = new QScrollArea(group);
        scroller->setWidgetResizable(true);
        scroller->setFrameShape(QFrame::NoFrame);
        scroller->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto* content = new QWidget(scroller);
        auto* contentLayout = new QVBoxLayout(content);
        contentLayout->setContentsMargins(0, 0, 0, 0);
        contentLayout->setSpacing(v8::formui::style::kRowGap);
        hasChildren = layoutGroupChildren(item, contentLayout);
        scroller->setWidget(content);
        const int height = v8::formui::layout::fixedHeight(item);
        // Группа без явной высоты ограничивается по Height в единицах формы.
        const int unitsHeight =
            int(std::lround(item.heightUnits * v8::formui::layout::kUnitPx));
        scroller->setFixedHeight(height > 0 ? height : std::max(60, unitsHeight));
        body->addWidget(scroller);
    } else {
        hasChildren = layoutGroupChildren(item, body);
    }
    if (!hasChildren && item.title.empty()) {
        delete group;
        return nullptr;
    }
    // Группа без видимых детей, скрытым заголовком и без рамки ничего не
    // рисует, но занимает в макете строку и зазор: у клиента 8.3.27 пустая
    // «Дополнительные реквизиты» не отодвигает закладки (ADR-0155).
    if (!hasChildren && v8::formui::layout::isInvisibleGroup(item)) {
        delete group;
        return nullptr;
    }
    return group;
}

QWidget* FormView::buildPopupGroupWidget(const v8::form::Item& item) {
    QString title = itemLabel(item);
    if (item.title.empty() && !item.titleDataPath.empty()) {
        // `<TitleDataPath>` — заголовок из реквизита формы (в подвале 1С это
        // «Мультивалютные суммы», подпись «Итого» остаётся статической).
        for (const v8::form::Attribute& attribute : form_.attributes) {
            if (v8::base::equalsIgnoreCase(attribute.name, item.titleDataPath) &&
                !attribute.synonym.empty()) {
                title = toQString(attribute.synonym);
                break;
            }
        }
    }
    auto* wrapper = new QWidget(previewContent_);
    auto* layout = new QHBoxLayout(wrapper);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* link = new v8::formui::Button(title, wrapper);
    link->setKind(v8::formui::Button::Kind::Hyperlink);
    link->setToolTip(QStringLiteral("Открыть «%1»").arg(title));
    layout->addWidget(link);
    layout->addStretch(1);

    const v8::form::Item* popupItem = &item;
    QObject::connect(link, &QAbstractButton::clicked, wrapper,
                     [this, popupItem, link, wrapper] {
        auto* popup = new QFrame(wrapper, Qt::Popup);
        popup->setObjectName(QStringLiteral("formPopupGroup"));
        popup->setFrameShape(QFrame::NoFrame);
        popup->setAttribute(Qt::WA_DeleteOnClose);
        popup->setStyleSheet(
            QStringLiteral("QFrame#formPopupGroup { background: %1; border: 1px solid %2; }")
                .arg(v8::formui::style::kFieldBackground.name(),
                     v8::formui::style::kBorder.name()));
        auto* body = new QVBoxLayout(popup);
        body->setContentsMargins(8, 8, 8, 8);
        body->setSpacing(v8::formui::style::kRowGap);
        auto* content = new QWidget(popup);
        auto* contentLayout = new QVBoxLayout(content);
        contentLayout->setContentsMargins(0, 0, 0, 0);
        contentLayout->setSpacing(v8::formui::style::kRowGap);
        layoutGroupChildren(*popupItem, contentLayout);
        body->addWidget(content);
        popup->setFixedSize(std::min(popup->sizeHint().width(), 900),
                            std::min(popup->sizeHint().height(), 600));
        popup->move(link->mapToGlobal(QPoint(0, link->height() + 2)));
        popup->show();
    });
    return wrapper;
}

QWidget* FormView::buildFieldWidget(const v8::form::Item& item) {
    // Выключенная автомаксимальная ширина без единого размера: платформе не из
    // чего считать ширину, и элемента на форме нет.  Так записано «Основание»
    // преамбулы авансового отчёта — у клиента 8.3.27 там пусто (ADR-0155).
    if (v8::formui::layout::hasZeroWidth(item)) {
        return nullptr;
    }
    const QString caption = fieldCaption(form_, item);
    const bool captionVisible = item.showTitle &&
                                item.titleLocation != v8::form::TitleLocation::None &&
                                !caption.isEmpty();

    // Вид значения может прийти из описания объекта (`applyObjectInfo`), а у
    // реквизитов самой формы («НачальныйОстатокПерерасход», «Получен аванс»)
    // тип записан в `<Attributes>` формы: без него поля-итоги не получают
    // числовой вид и не показывают «0», как в 1С.
    const v8::form::ValueKind valueKind = fieldValueKind(item);
    // Ширина контрола: объявленная в форме, урезанная остатком полосы значений
    // контейнера (у клиента правая колонка шапки оставила полю 161 px).
    const int controlWidth = fieldWidth(item);
    // Кнопка «перейти» — полоса внутри рамки поля, и объявленная ширина 1С
    // считается вместе с ней: у клиента «Организация» занимает 161 px, из них
    // 117 px текста и по 20 px на список и «перейти» (ADR-0158).  Поэтому
    // редактор получает всю ширину контрола, а не за вычетом кнопки.
    const bool openButton = wantsOpenButton(item, valueKind);
    const int editorWidth =
        controlWidth > 0
            ? std::max(v8::formui::layout::kMinFieldWidth, controlWidth)
            : -1;

    // Поле-надпись: «Основание:», ссылка «Состояние ЭДО:».  Подпись-ссылка
    // рисуется цветом ссылки, значение — отдельный элемент формы.
    if (item.fieldKind == v8::form::FieldKind::Label) {
        // Поле-надпись без подписи и без синонима — «надпись значения»: в XML
        // это `<LabelField>` с `<TitleLocation>None</TitleLocation>` и
        // `<DataPath>` на реквизит (`ТекущаяВалюта` подвала), и платформа
        // выводит в нём значение реквизита, а не текст.  Значений в превью
        // нет, поэтому надпись остаётся пустой, но место занимает объявленной
        // шириной: без неё ряд «Остаток / Перерасход: 0» сдвигался к краю.
        const bool valueLabel = isValueLabel(item);
        if (!valueLabel &&
            (!captionVisible || (item.title.empty() && item.synonym.empty()))) {
            return nullptr;
        }
        auto* label = new v8::formui::Label(
            valueLabel ? QString() : caption + QStringLiteral(":"), previewContent_);
        if (valueLabel) {
            // Объявленная ширина как есть: у поля ввода есть нижний предел
            // читаемой подписи, а надпись значения — место под значение, и 1С
            // отводит ей ровно `Width` (у «Текущей валюты» 4 единицы, но
            // ширина надписи не опускается ниже 40 px — как у клиента).
            const int width = v8::formui::layout::fixedWidth(item);
            if (width > 0) {
                label->setFixedWidth(width);
            }
            label->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
            return label;
        }
        label->setWordWrap(true);
        // Ссылкой 1С рисует значение поля-надписи, а не его подпись: у
        // «Состояния ЭДО» подпись остаётся обычным текстом #4D4D4D, а значение
        // («Требуется настройка») — синим #1C55AE (снимок клиента 8.3.27,
        // ADR-0158).  Значения в превью нет, поэтому подпись не красится
        // ссылкой.
        label->setMuted(true);
        return label;
    }

    QWidget* editor = nullptr;
    switch (item.fieldKind) {
    case v8::form::FieldKind::CheckBox: {
        // 1С: подпись «Цена включает НДС:» в колонке подписей, флажок — справа
        // от неё, в колонке значений.
        auto* box = new v8::formui::CheckBox(QString(), previewContent_);
        if (!captionVisible) {
            return box;
        }
        auto* row = new v8::formui::FieldRow(caption, box, previewContent_);
        const int columnWidth = captionWidth_ > 0 ? captionWidth_ : row->captionNaturalWidth();
        row->setCaptionWidth(columnWidth);
        // Строка флажка — 17 px, как у платформы: на снимке 8.3.27 коробка
        // 789..803 × 363..377 внутри ряда 361..377 (ADR-0152).  Фиксируем
        // высоту, иначе раскладка договорит лишний пиксель и шаг строк
        // разъедется с 34 px.
        row->setFixedHeight(v8::formui::style::kCheckSize + 2);
        // Зазор ряда FieldRow — 4 px: минимум не должен быть больше
        // естественной ширины, иначе колонка шапки шире расчётной.
        row->setMinimumWidth(columnWidth + box->minimumSizeHint().width() + 4);
        return row;
    }
    case v8::form::FieldKind::RadioButton: {
        auto* group = new QWidget(previewContent_);
        auto* layout = new QVBoxLayout(group);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(3);
        if (item.choiceItems.empty()) {
            layout->addWidget(new v8::formui::RadioButton(caption, group));
        } else {
            for (std::size_t i = 0; i < item.choiceItems.size(); ++i) {
                auto* radio = new v8::formui::RadioButton(toQString(item.choiceItems[i]), group);
                // Платформа держит один реквизит на несколько
                // `RadioButtonField`: «ОднаВалюта» и «НесколькоВалют» в форме
                // авансового отчёта связаны с `НесколькоВалют`, поэтому
                // отмечена только первая кнопка группы.  Раньше каждая
                // кнопка отмечалась в своей группе, и обе стояли отмеченными
                // (ADR-0151).
                if (i == 0 &&
                    (item.dataPath.empty() || checkedRadioPaths_.insert(item.dataPath).second)) {
                    radio->setChecked(true);
                }
                layout->addWidget(radio);
            }
        }
        // Подпись переключателя выводится той же общей веткой, что и у
        // остальных полей.  Раньше ранний return терял «Выполнять на:» и
        // «Режим извлечения:» — а без заголовка группа радиокнопок выглядела
        // безымянной.
        editor = group;
        break;
    }
    case v8::form::FieldKind::Calendar: {
        auto* date = new v8::formui::DateField(previewContent_);
        // `MaxWidth` с выключенной автомаксимальной шириной — фактическая
        // ширина поля даты; у «Даты» документа она равна 14 единицам.  Без
        // объявленной ширины платформа считает поле по представлению значения:
        // 101 px и кнопка календаря 22 px (ADR-0155).
        if (editorWidth > 0) {
            date->setFixedWidth(editorWidth);
        } else if (!v8::formui::layout::stretchesHorizontally(item)) {
            date->setFixedWidth(v8::formui::layout::kDateAutoWidth);
        } else {
            date->setMinimumWidth(v8::formui::layout::kDateAutoWidth);
        }
        editor = date;
        break;
    }
    case v8::form::FieldKind::SpreadSheetDocument: {
        auto* placeholder = new v8::formui::Label(
            QStringLiteral("Табличный документ · ") +
                (item.dataPath.empty() ? itemLabel(item) : toQString(item.dataPath)),
            previewContent_);
        placeholder->setAlignment(Qt::AlignCenter);
        placeholder->setMinimumHeight(160);
        // Заглушка табличного документа живёт внутри формы: её рамка и фон —
        // цвета гаммы формы, а не устройства; QSS здесь только для рамки.
        placeholder->setStyleSheet(
            QStringLiteral("border: 1px solid %1; background: %2; color: %3;")
                .arg(v8::formui::style::kBorder.name(),
                     v8::formui::style::kFieldBackground.name(),
                     v8::formui::style::kMuted.name()));
        return placeholder;
    }
    case v8::form::FieldKind::Input:
    case v8::form::FieldKind::Unknown:
    default: {
        const bool text = fieldUsesTextEdit(item);
        if (text) {
            auto* edit = new v8::formui::TextEdit(previewContent_);
            const int height = v8::formui::layout::multiLineFieldHeight(item);
            edit->setMinimumHeight(height);
            edit->setFixedHeight(height);
            if (editorWidth > 0) {
                edit->setFixedWidth(editorWidth);
            } else {
                edit->setMinimumWidth(240);
            }
            edit->setReadOnly(item.readOnly);
            editor = edit;
        } else if (valueKind == v8::form::ValueKind::Date) {
            auto* date = new v8::formui::DateField(previewContent_);
            // Поле даты без объявленной ширины: у клиента 8.3.27 оно 122 px
            // вместе с кнопкой календаря и не растягивается (ADR-0155).
            if (editorWidth > 0) {
                date->setFixedWidth(editorWidth);
            } else if (!v8::formui::layout::stretchesHorizontally(item)) {
                date->setFixedWidth(v8::formui::layout::kDateAutoWidth);
            } else {
                date->setMinimumWidth(v8::formui::layout::kDateAutoWidth);
            }
            editor = date;
        } else if (v8::formui::layout::dropsDownList(item, valueKind)) {
            // «Статус», «Валюта», «Закупка под деятельность»: поле со
            // стрелкой списка, текст не редактируется.
            auto* combo = new v8::formui::ComboField(previewContent_);
            if (editorWidth > 0) {
                combo->setFixedWidth(editorWidth);
            } else {
                combo->setMinimumWidth(valueKind == v8::form::ValueKind::Reference
                                           ? 280
                                           : 150);
            }
            combo->setReadOnly(item.readOnly);
            editor = combo;
        } else {
            v8::formui::LineEdit* input = nullptr;
            if (item.choiceButton && !item.listChoiceMode) {
                input = new v8::formui::ChoiceField(previewContent_);
            } else {
                input = new v8::formui::LineEdit(previewContent_);
            }
            if (editorWidth > 0) {
                input->setFixedWidth(editorWidth);
            } else {
                // Автоширина поля в 1С зависит от типа данных.  При известном
                // типе берём типовую ширину 1С: ссылочное поле — 280 px,
                // строка — 210; при HorizontalStretch Width — вес, и поле
                // растягивается вместе с колонкой.
                input->setMinimumWidth(valueKind == v8::form::ValueKind::Reference
                                           ? 280
                                           : 210);
            }
            input->setReadOnly(item.readOnly);
            // Пустая сумма в 1С показывает 0, а не пустую строку: так выглядят
            // прочитанные из документа «Получен аванс», «Израсходовано» и
            // «Отклонено».  Тип суммы известен из реквизита формы или из пути
            // к данным; у XML-выгрузки его нет у части полей, поэтому для
            // прочитанного поля с выравниванием вправо ноль ставится и при
            // неизвестном типе — это прежний признак суммы, который сам по
            // себе (ADR-0138) больше ничего не решает.
            const bool numericValue = valueKind == v8::form::ValueKind::Number;
            const bool unknownRightAligned = valueKind == v8::form::ValueKind::Unknown &&
                                             item.horizontalAlign == 2;
            if (item.readOnly && (numericValue || unknownRightAligned)) {
                input->setText(QStringLiteral("0"));
            }
            editor = input;
        }
        break;
    }
    }

    if (editor == nullptr) {
        return nullptr;
    }

    // Выравнивание значения (суммы — вправо) и цвет служебных значений
    // (`TextColor` формы, у отклонённой суммы — красный).
    if (auto* line = qobject_cast<QLineEdit*>(editor)) {
        if (item.horizontalAlign >= 0) {
            line->setAlignment(item.horizontalAlign == 2 ? Qt::AlignRight
                               : item.horizontalAlign == 1 ? Qt::AlignHCenter
                                                           : Qt::AlignLeft);
        }
        if (const QColor color = styleTokenColor(item.textColor); color.isValid()) {
            if (auto* field = dynamic_cast<v8::formui::LineEdit*>(editor)) {
                field->setValueColor(color);
            } else {
                QPalette colors = line->palette();
                colors.setColor(QPalette::Text, color);
                line->setPalette(colors);
            }
        }
    }

    // Кнопка «перейти» — полоса внутри рамки поля, как у платформы: у
    // «Организации» она стоит справа от полосы списка, у «Подотчётного
    // лица» — справа от «…».  Поле уже получило объявленную ширину вместе с
    // ней, поэтому отдельного контрола в строке больше нет (ADR-0158).
    if (openButton) {
        if (auto* line = dynamic_cast<v8::formui::LineEdit*>(editor)) {
            line->addFieldButton(v8::formui::LineEdit::FieldButton::Goto);
        } else {
            // Неполевой контрол (например, надпись ссылки): прежняя отдельная
            // кнопка справа, и ширина редактора на неё урезается.
            auto* box = new QWidget(previewContent_);
            auto* layout = new QHBoxLayout(box);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->setSpacing(kOpenButtonGap);
            if (controlWidth > 0) {
                editor->setFixedWidth(std::max(v8::formui::layout::kMinFieldWidth,
                                               controlWidth - kOpenButtonWidth - kOpenButtonGap));
            }
            editor->setParent(box);
            layout->addWidget(editor);
            auto* open = new v8::formui::Button(QString(), box);
            open->setGlyph(v8::formui::Glyph::Open);
            open->setIconOnly(true);
            open->setMinimumWidth(kOpenButtonWidth);
            open->setMaximumWidth(kOpenButtonWidth);
            // Кнопка живёт в строке поля, а строка у платформы 25 px; прежние
            // 26 px растягивали ряд и сбивали шаг строк (ADR-0152).
            open->setFixedHeight(v8::formui::style::kFieldHeight);
            open->setToolTip(QStringLiteral("Открыть"));
            layout->addWidget(open);
            editor = box;
        }
    }

    if (!captionVisible) {
        return editor;
    }

    // В 1С подпись поля справа выровнена и заканчивается двоеточием; FieldRow
    // делает это сам, поэтому отдельные ярлыки для Auto/Left не нужны.
    if (item.titleLocation == v8::form::TitleLocation::Auto ||
        item.titleLocation == v8::form::TitleLocation::Left) {
        auto* row = new v8::formui::FieldRow(caption, editor, previewContent_);
        // Колонку подписей задаёт контейнер: в вертикальной группе значения
        // стоят на одной вертикали (в 1С — ThroughAlign), а горизонтальный
        // ряд наследует её у родителя.  Без контейнера подпись прилегает к
        // полю, как у одиночного элемента формы.
        const int columnWidth = captionWidth_ > 0 ? captionWidth_
                                                  : row->captionNaturalWidth();
        row->setCaptionWidth(columnWidth);
        row->setFieldExpanding(v8::formui::layout::stretchesHorizontally(item));
        const int fieldSpanWidth = editor->minimumWidth() > 0
                                       ? editor->minimumWidth()
                                       : std::max(60, editor->sizeHint().width());
        // Минимум строки — подпись, зазор FieldRow 4 px и поле: иначе минимум
        // строки больше её естественной ширины, и колонка шапки получается
        // шире расчётной (у клиента 379 px, ADR-0154).
        row->setMinimumWidth(columnWidth + fieldSpanWidth + 4);
        // Однострочное поле — ровно 25 px, как у платформы: шаг строк 34 =
        // 25 + зазор 9 (замер 8.3.27, ADR-0152).  Без фиксации раскладка
        // отдавала строке лишний пиксель, и шаг становился 35.
        if (editor->minimumSizeHint().height() <= v8::formui::style::kFieldHeight + 4) {
            row->setFixedHeight(v8::formui::style::kFieldHeight);
        }
        return row;
    }

    auto* box = new QWidget(previewContent_);
    QBoxLayout* layout = nullptr;
    if (item.titleLocation == v8::form::TitleLocation::Top ||
        item.titleLocation == v8::form::TitleLocation::Bottom) {
        layout = new QVBoxLayout(box);
    } else {
        layout = new QHBoxLayout(box);
    }
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto* label = new v8::formui::Label(caption, box);
    const bool labelFirst = item.titleLocation != v8::form::TitleLocation::Right &&
                            item.titleLocation != v8::form::TitleLocation::Bottom;
    if (labelFirst) {
        layout->addWidget(label);
        layout->addWidget(editor);
    } else {
        layout->addWidget(editor);
        layout->addWidget(label);
    }
    if (item.titleLocation == v8::form::TitleLocation::Top ||
        item.titleLocation == v8::form::TitleLocation::Bottom) {
        layout->setAlignment(Qt::AlignLeft);
    } else {
        layout->addStretch(1);
    }
    editor->setParent(box);
    return box;
}

QWidget* FormView::buildButtonWidget(const v8::form::Item& item) {
    auto* button = new v8::formui::Button(itemLabel(item), previewContent_);
    button->setKind(item.defaultButton ? v8::formui::Button::Kind::Primary
                                       : v8::formui::Button::Kind::Normal);
    if (item.buttonRepresentation == u"Picture") {
        // `Representation=Picture` — кнопка-значок: картинка своя или из
        // команды, иначе значок палитры.  Подписи у неё нет, поэтому ширина
        // 30 px, а не по тексту: «Считать карту лояльности» у клиента УТ —
        // значок справа от поля «Клиент».
        const QPixmap picture = itemPicture(item);
        if (!picture.isNull()) {
            button->setPixmap(picture);
        } else {
            button->setGlyph(buttonGlyph(item));
        }
        button->setIconOnly(true);
        button->setMinimumWidth(30);
        button->setMaximumWidth(40);
    } else {
        button->setMinimumWidth(qMax(96, button->fontMetrics().horizontalAdvance(
                                             itemLabel(item)) +
                                         24));
        button->setMaximumWidth(320);
    }
    button->setToolTip(itemLabel(item));
    button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    return button;
}

QWidget* FormView::buildTableWidget(const v8::form::Item& item) {
    const auto columnLabel = [this](const v8::form::Item& column) {
        if (!column.title.empty()) {
            return toQString(column.title);
        }
        // Стандартный реквизит строки табличной части: платформа подписывает
        // колонку «N», а не именем поля.  В XML-выгрузке путь —
        // `Объект.ПрочиеРасходы.LineNumber`, и без этой ветки в шапке стояло
        // «ПрочиеРасходыНомерСтроки» (ADR-0148).  В двоичной записи путь
        // адресован UUID, а номер строки помечен кодом `-2`: там синоним
        // «Номер строки» из описания объекта тоже не подпись колонки — у
        // клиента 8.3.27 в шапке «N», и колонка 90 px, а не 111 (ADR-0208).
        if (v8::formui::layout::isRowNumberColumn(column)) {
            return QStringLiteral("N");
        }
        // Синоним колонки из метаданных табличной части (applyObjectInfo).
        if (!column.synonym.empty()) {
            return toQString(column.synonym);
        }
        const std::u16string key =
            column.dataPath.empty() ? column.name : column.dataPath;
        for (const v8::form::Attribute& attribute : form_.attributes) {
            if ((!key.empty() && (attribute.name == key ||
                                  v8::base::equalsIgnoreCase(attribute.name, key))) &&
                !attribute.synonym.empty()) {
                return toQString(attribute.synonym);
            }
        }
        // Поле-картинка без заголовка (значок «контрагент не проверен») 1С
        // оставляет в шапке пустым: имени реквизита там не видно никогда.
        if (column.fieldKind == v8::form::FieldKind::Picture) {
            return QString();
        }
        return column.name.empty() ? QStringLiteral("Колонка") : toQString(column.name);
    };
    QStringList headers;
    /// Имена элементов формы, из которых построены колонки: в выгрузке
    /// `Form.xml` колонку зовут по имени, а подпись в шапке у неё своя.
    std::vector<std::u16string> columnNames;
    /// Ширина колонки в единицах формы 1С; 0 — автоширина.
    QVector<int> columnWidths;
    /// Пиктограмма шапки колонки (`<HeaderPicture>` поля-картинки): пустая —
    /// колонка подписана текстом.
    std::vector<QPixmap> columnPictures;
    /// Заголовки групп колонок (`ColumnGroup`): 1С рисует их полосой над
    /// шапкой таблицы, а сами колонки остаются обычными.
    std::vector<v8::formui::ColumnGroupSpan> columnGroups;
    // Колонки динамического списка — поля самого списка: элемент без DataPath
    // к списку не привязан, и платформа колонкой его не считает (замер
    // ADR-0203: в форме списка авансовых отчетов «Перерасход» не выводится).
    const bool dynamicList = v8::form::isDynamicListTable(form_, item);
    const std::function<void(const v8::form::Item&, int)> collect =
        [this, &headers, &columnNames, &columnWidths, &columnPictures, &columnGroups,
         &collect, &columnLabel, dynamicList](const v8::form::Item& node, int depth) {
            for (const v8::form::Item& child : node.children) {
                if (!child.visible || isServiceItem(child)) {
                    continue;
                }
                if ((child.type == v8::form::ItemType::Field ||
                     child.type == v8::form::ItemType::Column) &&
                    child.dataPath.empty() && dynamicList) {
                    continue;
                }
                if (child.type == v8::form::ItemType::Field ||
                    child.type == v8::form::ItemType::Column) {
                    headers << columnLabel(child);
                    columnNames.push_back(child.name);
                    columnPictures.push_back(child.headerPicture.empty()
                                                ? QPixmap()
                                                : pictureFor(child.headerPicture));
                    // Ширина колонки: явный Width или фиксированная
                    // максимальная ширина (AutoMaxWidth=false + MaxWidth);
                    // 0 — колонка делит остаток.
                    columnWidths.append(v8::formui::layout::widthUnits(child));
                } else if (child.type == v8::form::ItemType::Group && child.groupKind == 2) {
                    // Группа колонок: её колонки идут подряд, а заголовок
                    // 1С выводит отдельной полосой над ними.
                    const int first = static_cast<int>(headers.size());
                    collect(child, depth + 1);
                    const int count = static_cast<int>(headers.size()) - first;
                    if (count > 0 && !child.title.empty()) {
                        columnGroups.push_back(
                            {toQString(child.title), first, count, depth});
                    }
                } else if (child.type == v8::form::ItemType::Group &&
                           (child.groupKind == 8 || child.groupKind == 5 || child.groupKind == 3)) {
                    collect(child, depth);
                }
            }
        };
    collect(item, 0);
    if (headers.isEmpty()) {
        headers << QStringLiteral("Колонка 1") << QStringLiteral("Колонка 2");
        columnWidths << 0 << 0;
        columnNames.clear();
        columnPictures.clear();
    }

    auto* table = new v8::formui::Table(previewContent_);
    table->setColumnCount(headers.size());
    table->setHorizontalHeaderLabels(headers);
    table->setColumnNames(columnNames);
    table->setColumnHeaderPictures(std::move(columnPictures));
    table->setColumnGroups(std::move(columnGroups));
    table->verticalHeader()->setVisible(false);
    // Явная Width колонки — фиксированная ширина в тех же единицах, что и у
    // остальных элементов (9,25 px на единицу, ADR-0153); остальные колонки
    // получают автоширину по заголовку и делят свободное место страницы.
    std::vector<v8::formui::ColumnSize> sizes;
    sizes.reserve(static_cast<std::size_t>(headers.size()));
    for (int index = 0; index < headers.size(); ++index) {
        const int units = columnWidths.value(index);
        const bool explicitWidth = units > 0;
        // Колонка без заголовка — значок: узкая и не растягивается.
        const bool iconColumn = !explicitWidth && headers.at(index).isEmpty();
        sizes.push_back(
            {explicitWidth
                 ? std::clamp(int(std::lround(units * v8::formui::layout::kUnitPx)), 40, 400)
                 : (iconColumn ? v8::formui::style::kIconColumnWidth : 0),
             !explicitWidth && !iconColumn});
    }
    table->setColumnSizes(std::move(sizes));
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::NoSelection);
    // Пустая таблица 1С показывает только шапку и белое поле: фиктивные
    // строки выдавали бы форму за заполненную, а данных в превью нет.
    table->setRowCount(0);
    if (v8::formui::layout::stretchesVertically(item)) {
        // Таблица по умолчанию заполняет высоту страницы; собственные
        // полосы прокрутки QTableWidget даёт сам.
        table->setMinimumHeight(120);
    } else if (const int height = v8::formui::layout::fixedHeight(item); height > 0) {
        table->setFixedHeight(height);
    } else {
        table->setFixedHeight(160);
    }

    return table;
}

QWidget* FormView::buildTableCommandBarWidget(const v8::form::Item& item) {
    // Панель лежит дочерним узлом таблицы (группа вида 9 или автоматическая
    // панель), иногда внутри группы; контекстное меню (вид 8) — не панель.
    const std::function<const v8::form::Item*(const v8::form::Item&)> find =
        [&find](const v8::form::Item& node) -> const v8::form::Item* {
            for (const v8::form::Item& child : node.children) {
                if (child.type == v8::form::ItemType::AutoCommandBar ||
                    (child.type == v8::form::ItemType::Group && child.groupKind == 9)) {
                    return &child;
                }
                if (child.type == v8::form::ItemType::Group && child.groupKind != 8) {
                    if (const v8::form::Item* found = find(child)) {
                        return found;
                    }
                }
            }
            return nullptr;
        };
    const v8::form::Item* bar = find(item);
    if (bar == nullptr) {
        // Панели в записи нет, но «дополнения» есть: платформа всё равно
        // рисует полосу со строкой поиска.
        return (item.hasSearchString || item.hasSearchControl)
                   ? buildCommandBarWidget(v8::form::Item{}, &item)
                   : nullptr;
    }
    return buildCommandBarWidget(*bar, &item);
}

QWidget* FormView::buildDecorationWidget(const v8::form::Item& item) {
    // Декорация-картинка: у 1С это значок без подписи (предупреждение о
    // контрагенте, пиктограмма «Внимание»), поэтому вместо текста рисуется
    // растром.  Заголовок `PictureDecoration` платформа не выводит никогда —
    // он остаётся только подсказкой, даже если конфигурация его заполнила
    // («Картинка отгрузка запрещена» в форме реализации УТ), а декорация без
    // картинки не занимает места.
    if (item.pictureDecoration) {
        if (item.picture.empty()) {
            return nullptr;
        }
        auto* icon = new v8::formui::Label(QString(), previewContent_);
        // Сначала настоящая картинка конфигурации, затем значок палитры
        // («Внимание»), иначе пустое место (ADR-0135, ADR-0136).
        const QPixmap picture = itemPicture(item);
        if (!picture.isNull()) {
            icon->setPixmap(picture.scaled(16, 16, Qt::KeepAspectRatio,
                                           Qt::SmoothTransformation));
            icon->setFixedSize(16, 16);
        } else if (const v8::formui::Glyph glyph = buttonGlyph(item);
                   glyph != v8::formui::Glyph::None && glyph != v8::formui::Glyph::More) {
            // `More` — заглушка «неизвестная команда» для кнопок; у
            // декорации команды нет, и многоточие вместо значка было бы
            // выдумкой: место остаётся пустым, как у картинки, которой нет в
            // выгрузке.
            icon->setPixmap(v8::formui::glyphPixmap(glyph, 16));
            icon->setFixedSize(16, 16);
        }
        icon->setToolTip(item.title.empty() ? toQString(item.picture)
                                            : toQString(item.title));
        return icon;
    }
    auto* label = new v8::formui::Label(itemLabel(item), previewContent_);
    label->setWordWrap(true);
    if (item.hyperlink) {
        // `LabelDecoration` с `<Hyperlink>true</Hyperlink>` — ссылка:
        // «Отгрузка клиенту запрещена» (красная) и «Декорация валюты»
        // (синяя) у клиента УТ подчёркнуты и нажаты.
        label->setLink(true);
    } else if (!item.title.empty()) {
        label->setBold(true);
    }
    if (const QColor color = styleTokenColor(item.textColor); color.isValid()) {
        label->setTextColor(color);
    }
    return label;
}

void FormView::fillAttributes() {
    if (attributes_ == nullptr) {
        return;
    }
    const QSignalBlocker blocker(attributes_);
    attributes_->clear();
    std::set<QString> usedPaths;
    collectAttributeDataPaths(form_.items, &usedPaths);
    for (const v8::form::Attribute& attribute : form_.attributes) {
        const QString attributeName = toQString(attribute.name);
        auto* nameItem = new QTreeWidgetItem(attributes_);
        nameItem->setText(0, attributeName +
                                 (attribute.isMain ? QStringLiteral(" (главный)") : QString()));
        nameItem->setData(0, Qt::UserRole, attributeName);
        nameItem->setData(0, Qt::UserRole + 1, attribute.isMain);
        nameItem->setData(0, Qt::UserRole + 2, QString());
        if (attribute.isMain) {
            nameItem->setToolTip(
                0, QStringLiteral("Главный реквизит формы удалить нельзя"));
        }
        nameItem->setText(1, toQString(attribute.synonym));
        const bool onForm = usedPaths.find(attributeName) != usedPaths.end();
        nameItem->setText(2, onForm ? QStringLiteral("●") : QString());
        nameItem->setTextAlignment(2, Qt::AlignCenter);
        nameItem->setData(2, Qt::UserRole, onForm);
        nameItem->setToolTip(
            2, onForm ? QStringLiteral("Есть элемент формы с путём данных «%1»").arg(attributeName)
                      : QStringLiteral("Элемент с путём данных «%1» на форму не выведен")
                            .arg(attributeName));
        nameItem->setText(4, attributeTypeText(attribute));

        for (const v8::form::Attribute& column : attribute.columns) {
            const QString columnName = toQString(column.name);
            const QString fullPath = attributeName + QLatin1Char('.') + columnName;
            auto* columnItem = new QTreeWidgetItem(nameItem);
            columnItem->setText(0, columnName);
            columnItem->setData(0, Qt::UserRole, attributeName);
            columnItem->setData(0, Qt::UserRole + 1, attribute.isMain);
            columnItem->setData(0, Qt::UserRole + 2, columnName);
            columnItem->setText(1, toQString(column.synonym));
            const bool columnOnForm = usedPaths.find(fullPath) != usedPaths.end();
            columnItem->setText(2, columnOnForm ? QStringLiteral("●") : QString());
            columnItem->setTextAlignment(2, Qt::AlignCenter);
            columnItem->setData(2, Qt::UserRole, columnOnForm);
            columnItem->setToolTip(
                2, columnOnForm
                       ? QStringLiteral("Есть элемент формы с путём данных «%1»").arg(fullPath)
                       : QStringLiteral("Элемент с путём данных «%1» на форму не выведен")
                             .arg(fullPath));
            const bool useAlways =
                std::find(attribute.useAlwaysFields.begin(), attribute.useAlwaysFields.end(),
                          std::u16string(attribute.name + u"." + column.name)) !=
                attribute.useAlwaysFields.end();
            Qt::ItemFlags flags = columnItem->flags() | Qt::ItemIsUserCheckable;
            if (useAlwaysHandler_ == nullptr) {
                flags &= ~Qt::ItemIsUserCheckable;
            }
            columnItem->setFlags(flags);
            columnItem->setCheckState(3, useAlways ? Qt::Checked : Qt::Unchecked);
            columnItem->setData(3, Qt::UserRole, useAlways);
            columnItem->setToolTip(
                3, useAlways ? QStringLiteral("Поле используется всегда: %1").arg(fullPath)
                             : QStringLiteral("Поле не используется всегда: %1").arg(fullPath));
            columnItem->setText(4, attributeTypeText(column));
        }
        if (nameItem->childCount() > 0) {
            nameItem->setExpanded(expandedAttributeColumns_.find(attributeName) !=
                                  expandedAttributeColumns_.end());
        }
    }
    if (attributes_->topLevelItemCount() == 0) {
        auto* empty = new QTreeWidgetItem(attributes_);
        empty->setText(0, QStringLiteral("Нет реквизитов формы"));
    }
    attributes_->clearSelection();
    updateAttributeButtons();
}

void FormView::fillCommands() {
    commands_->setRowCount(0);
    for (const v8::form::Command& command : form_.commands) {
        const int row = commands_->rowCount();
        commands_->insertRow(row);
        auto* nameItem = new QTableWidgetItem(toQString(command.name));
        nameItem->setData(Qt::UserRole, toQString(command.name));
        commands_->setItem(row, 0, nameItem);
        commands_->setItem(row, 1, new QTableWidgetItem(toQString(command.synonym)));
        commands_->setItem(row, 2, new QTableWidgetItem(toQString(command.action)));
    }
    if (commands_->rowCount() == 0) {
        commands_->insertRow(0);
        commands_->setItem(0, 0, new QTableWidgetItem(QStringLiteral("Нет команд формы")));
    }
    commands_->clearSelection();
}

void FormView::fillModule() {
    // Программная загрузка текста не должна приниматься за правку модуля и
    // сбрасывать историю формы, которую как раз перечитывают после записи.
    fillingModule_ = true;
    module_->setPlainText(toQString(form_.moduleText));
    fillingModule_ = false;
    module_->setPlaceholderText(externalEditing_
                                    ? QStringLiteral("Модуль формы пуст — можно писать код.")
                                    : QStringLiteral("Модуль формы пуст."));
    if (module_->document() != nullptr) {
        module_->document()->setModified(false);
    }
    updateModuleDirtyUi(false);
    if (modulePage_ != nullptr) {
        const int index = tabs_->indexOf(modulePage_);
        if (index >= 0) {
            tabs_->setTabText(index, QStringLiteral("Модуль"));
        }
    }
}

void FormView::fillXml() {
    if (xmlView_ == nullptr) {
        return;
    }
    const bool xmlSource =
        elementName_.endsWith(QStringLiteral(".xml"), Qt::CaseInsensitive);
    QString text;
    QString hint;
    if (xmlSource) {
        QFile file(elementName_);
        if (file.open(QIODevice::ReadOnly)) {
            text = QString::fromUtf8(file.readAll());
            hint = QStringLiteral("Исходный текст Form.xml (только чтение).");
        } else {
            hint = QStringLiteral("Не удалось прочитать исходный Form.xml: %1")
                       .arg(file.errorString());
        }
    } else if (!elementName_.isEmpty()) {
        text = QStringLiteral(
            "XML-текст недоступен: этот источник хранит форму в двоичном виде.\n\n"
            "Элемент: %1\n\n"
            "Чтобы увидеть Form.xml, выгрузите форму из Конфигуратора 1С "
            "или откройте существующую XML-выгрузку.")
                   .arg(elementName_);
        hint = QStringLiteral("Для двоичной формы (.epf/.erf или базы 1CD) "
                              "исходный XML платформой не хранится.");
    } else {
        text = QStringLiteral("У этой формы нет связанного XML-файла.");
        hint = QStringLiteral("XML-выгрузки для этого источника нет.");
    }
    xmlView_->setPlainText(text);
    if (xmlHint_ != nullptr) {
        xmlHint_->setText(hint);
    }
}
