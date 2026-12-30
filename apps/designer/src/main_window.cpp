#include "main_window.h"

#include "information_register_dialog.h"
#include "accumulation_register_dialog.h"
#include "accounting_register_dialog.h"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>

#include <QAction>
#include <QActionGroup>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMdiSubWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPersistentModelIndex>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QSize>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStringList>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>
#include <QVersionNumber>

#include "bsl_editor.h"
#include "bsl_highlighter.h"
#include "catalog_create.h"
#include "common_module_dialog.h"
#include "common_attribute_dialog.h"
#include "exchange_plan_dialog.h"
#include "filter_criterion_dialog.h"
#include "event_subscription_dialog.h"
#include "journal_column_dialog.h"
#include "scheduled_job_dialog.h"
#include "template_dialog.h"
#include "object_dialog.h"
#include "session_parameter_dialog.h"
#include "catalog_edit.h"
#include "external_form_tree.h"
#include "external_object_dialog.h"
#include "catalog_attribute_dialog.h"
#include "catalog_edit_dialog.h"
#include "document_area.h"
#include "cf_catalog.h"
#include "form_create_dialog.h"
#include "form_command_dialog.h"
#include "form_view.h"
#include "formdesign/form_designer.h"
#include "formdesign/form_inspector.h"
#include "formui/form_theme.h"
#include "formui/form_pictures.h"
#include "formui/gallery.h"
#include "metadata_icons.h"
#include "mxledit/mxl_editor.h"
#include "mxledit/mxl_xml.h"
#include "mxl_view.h"
#include "object_palette.h"
#include "object_inspector.h"
#include "open_file_texts.h"
#include "shell/build_info.h"
#include "shell/chrome.h"
#include "shell/theme.h"
#include "shell/metadata_tree.h"
#include "v8/base/diagnostic.h"
#include "v8/base/string_utils.h"
#include "v8/bsl/interpreter.h"
#include "v8/bsl/parser.h"
#include "v8/form/form.h"
#include "v8/form/form_dump_create.h"
#include "v8/form/form_styles.h"
#include "v8/metadata/config_writer.h"
#include "v8/metadata/external_object.h"
#include "v8/metadata/object_kinds.h"
#include "v8/metadata/object_templates.h"
#include "v8/metadata/platform_cache.h"
#include "v8/metadata/object_view.h"
#include "v8/mxl/mxl_edit.h"
#include "v8/mxl/mxl_reader.h"
#include "v8/mxl/mxl_validate.h"
#include "v8/storage/database_create.h"
#include "v8/storage/database_writer.h"

namespace texts = v8::designer::texts;

namespace {

/// Строка дерева: высоту задаёт делегат, потому что QSS не умеет менять
/// sizeHint строки.  Значение регулируется «Вид → Интервал в дереве…» и
/// хранится в настройках (по умолчанию 26 px — компактнее прежних 32).
class TreeRowDelegate : public QStyledItemDelegate {
public:
    explicit TreeRowDelegate(QObject* parent = nullptr) : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QSize size = QStyledItemDelegate::sizeHint(option, index);
        size.setHeight(v8::shell::treeRowHeight());
        return size;
    }
};

/// Роли узлов дерева. Значение Qt::UserRole больше не используется напрямую:
/// индексы объекта и реквизита хранятся раздельно, чтобы клик по реквизиту
/// открывал свойства объекта вместе с выбранным реквизитом.
enum TreeRole {
    NodeKindRole = Qt::UserRole,
    ObjectIndexRole,
    CategoryIndexRole,
    SectionIndexRole,
    EntryIndexRole,
    ChildEntryIndexRole,
    SectionsLoadedRole,
    /// GUID объекта или коллекции: по нему ищет фильтр дерева, как в 1С.
    ItemGuidRole,
};

enum class TreeNodeKind {
    Root,
    Group,
    Category,
    Object,
    Section,
    Attribute,
};

QString toQString(const std::u16string& text) {
    return QString::fromStdU16String(text);
}

/// Вид значения по строке типа из метаданных конфигурации («Дата»,
/// «СправочникСсылка.Организации», «Строка(100)», …).  Двоичная форма из
/// `.1CD` хранит вместо имён реквизитов только UUID, поэтому подписи и вид
/// поля восстанавливаются по описанию объекта (ADR-0127).
v8::form::ValueKind valueKindFromCfType(const std::u16string& typeText) {
    if (typeText.empty()) {
        return v8::form::ValueKind::Unknown;
    }
    if (typeText == u"Булево") {
        return v8::form::ValueKind::Boolean;
    }
    if (typeText == u"Дата" || typeText.rfind(u"Дата", 0) == 0) {
        return v8::form::ValueKind::Date;
    }
    if (typeText == u"Число" || typeText.rfind(u"Число", 0) == 0) {
        return v8::form::ValueKind::Number;
    }
    if (typeText.rfind(u"Строка", 0) == 0) {
        return typeText == u"Строка" ? v8::form::ValueKind::UnlimitedString
                                     : v8::form::ValueKind::String;
    }
    if (typeText.find(u"ПеречислениеСсылка") != std::u16string::npos) {
        return v8::form::ValueKind::Enum;
    }
    if (typeText.find(u"Ссылка") != std::u16string::npos) {
        return v8::form::ValueKind::Reference;
    }
    // «ОпределяемыйТип.ДенежнаяСумма…» — составной тип, но суммы 1С всегда
    // показывает числом: пустая сумма — «0».
    if (typeText.find(u"Денежная") != std::u16string::npos ||
        typeText.find(u"Сумма") != std::u16string::npos) {
        return v8::form::ValueKind::Number;
    }
    return v8::form::ValueKind::Unknown;
}

v8::form::ObjectAttribute formAttributeFromEntry(const v8::metadata::cf::Entry& entry) {
    v8::form::ObjectAttribute attribute;
    attribute.guid = entry.guid;
    attribute.name = entry.name;
    attribute.synonym = entry.synonym;
    attribute.typeName = entry.typeText;
    attribute.kind = valueKindFromCfType(entry.typeText);
    // Строка неограниченной длины платформа всегда рисует многострочной;
    // у строки с длиной «Многострочный» — свойство реквизита, и его читает
    // разбор метаданных (см. `Entry::multiLine`).
    attribute.multiLine = entry.multiLine || entry.typeText == u"Строка";
    for (const v8::metadata::cf::Entry& child : entry.children) {
        attribute.columns.push_back(formAttributeFromEntry(child));
    }
    return attribute;
}

/// Вид объекта-владельца формы в терминах модели формы: у выгрузки это имя
/// элемента коллекции (`Document`), у конфигурации — подпись вида («Документ»).
std::u16string formObjectKind(const std::u16string& typeTitle) {
    if (typeTitle == u"Документ") {
        return u"Document";
    }
    if (typeTitle == u"Справочник") {
        return u"Catalog";
    }
    return typeTitle;
}

/// Объект конфигурации по строке типа реквизита: «СправочникСсылка.Банки» →
/// справочник «Банки».  Составной тип перечисляет виды через запятую, поэтому
/// берётся первый вид, объект которого есть в конфигурации.  nullptr — тип не
/// ссылочный или объекта в конфигурации нет.
v8::metadata::cf::Object* findReferenceObject(v8::metadata::cf::Reader& reader,
                                              const std::u16string& typeText,
                                              std::u16string* typeName) {
    std::size_t start = 0;
    while (start < typeText.size()) {
        const std::size_t comma = typeText.find(u',', start);
        std::u16string part = typeText.substr(
            start, comma == std::u16string::npos ? std::u16string::npos : comma - start);
        while (!part.empty() && (part.front() == u' ' || part.front() == u'\t')) {
            part.erase(part.begin());
        }
        while (!part.empty() && (part.back() == u' ' || part.back() == u'\t')) {
            part.pop_back();
        }
        const std::size_t dot = part.find(u'.');
        if (dot != std::u16string::npos) {
            const std::u16string_view prefix = std::u16string_view(part).substr(0, dot);
            const bool reference = prefix == u"СправочникСсылка" ||
                                   prefix == u"ДокументСсылка";
            if (reference) {
                const std::u16string name = part.substr(dot + 1);
                for (v8::metadata::cf::Category& category :
                     reader.configuration().categories) {
                    for (v8::metadata::cf::Object& object : category.objects) {
                        if (!v8::base::equalsIgnoreCase(object.name, name)) {
                            continue;
                        }
                        *typeName = part;
                        return &object;
                    }
                }
            }
        }
        if (comma == std::u16string::npos) {
            break;
        }
        start = comma + 1;
    }
    return nullptr;
}

/// Описание документа/справочника из конфигурации в той же модели, что и
/// XML-выгрузка объекта: синонимы, UUID и виды реквизитов.  Двоичная форма
/// ссылается на реквизиты UUID, и без этого слоя поля показывались бы именами
/// UUID, как в базе для разработки.
v8::form::ObjectInfo formObjectInfo(v8::metadata::cf::Reader& reader,
                                    const v8::metadata::cf::Object& object) {
    v8::form::ObjectInfo info;
    info.name = object.name;
    info.synonym = object.synonym;
    info.kind = formObjectKind(object.typeTitle);
    for (const v8::metadata::cf::Section& section : object.sections) {
        if (section.kind == v8::metadata::cf::SectionKind::Attributes) {
            for (const v8::metadata::cf::Entry& entry : section.entries) {
                info.attributes.push_back(formAttributeFromEntry(entry));
            }
        } else if (section.kind == v8::metadata::cf::SectionKind::TabularSections) {
            for (const v8::metadata::cf::Entry& entry : section.entries) {
                info.tabularSections.push_back(formAttributeFromEntry(entry));
            }
        }
    }
    // Реквизиты чужих объектов, на которые ссылаются реквизиты формы: в
    // двоичной записи вложенный реквизит ссылочного поля адресован GUID-ом, и
    // без метаданных объекта-цели путь показывал бы UUID вместо имени
    // (`Объект.dfe34051-….40bed47b-…` вместо `Объект.Банк.Город`, ADR-0227).
    // Ссылочными бывают и колонки табличных частей: у «Акта о расхождениях
    // после приемки» колонка `НоменклатураПартнера` ссылается на справочник,
    // а вложенный `Артикул` записан её GUID-ом.
    const auto addReference = [&reader, &info](const v8::form::ObjectAttribute& attribute) {
        std::u16string typeName;
        v8::metadata::cf::Object* target =
            findReferenceObject(reader, attribute.typeName, &typeName);
        if (target == nullptr) {
            return;
        }
        const bool known = std::any_of(
            info.references.begin(), info.references.end(),
            [&typeName](const v8::form::ObjectReference& reference) {
                return v8::base::equalsIgnoreCase(reference.typeName, typeName);
            });
        if (known || !reader.loadSections(*target)) {
            return;
        }
        v8::form::ObjectReference reference;
        reference.typeName = typeName;
        reference.kind = formObjectKind(target->typeTitle);
        for (const v8::metadata::cf::Section& section : target->sections) {
            if (section.kind != v8::metadata::cf::SectionKind::Attributes) {
                continue;
            }
            for (const v8::metadata::cf::Entry& entry : section.entries) {
                reference.attributes.push_back(formAttributeFromEntry(entry));
            }
        }
        info.references.push_back(std::move(reference));
    };
    for (const v8::form::ObjectAttribute& attribute : info.attributes) {
        addReference(attribute);
    }
    for (const v8::form::ObjectAttribute& table : info.tabularSections) {
        for (const v8::form::ObjectAttribute& column : table.columns) {
            addReference(column);
        }
    }
    return info;
}

/// Hex-представление двоичного макета: конфигуратор 1С для двоичных данных
/// открывает редактор, здесь достаточно первых строк для опознания.
QString hexPreview(const std::vector<std::uint8_t>& bytes, std::size_t limit) {
    const std::size_t count = std::min(bytes.size(), limit);
    QString text;
    text.reserve(static_cast<int>(count * 4));
    for (std::size_t offset = 0; offset < count; offset += 16) {
        text +=
            QStringLiteral("%1  ").arg(static_cast<qulonglong>(offset), 8, 16, QLatin1Char('0'));
        const std::size_t end = std::min(offset + 16, count);
        for (std::size_t index = offset; index < end; ++index) {
            text += QStringLiteral("%1 ").arg(bytes[index], 2, 16, QLatin1Char('0'));
        }
        for (std::size_t index = end; index < offset + 16; ++index) {
            text += QStringLiteral("   ");
        }
        text += QStringLiteral(" ");
        for (std::size_t index = offset; index < end; ++index) {
            const std::uint8_t byte = bytes[index];
            text += (byte >= 0x20 && byte < 0x7F) ? QChar(byte) : QChar(u'.');
        }
        text += QLatin1Char('\n');
    }
    if (bytes.size() > count) {
        text += QStringLiteral("…\n");
    }
    return text;
}

/// Пункт контекстного меню модуля в формулировке 1С: «Открыть модуль …», где
/// слово «модуль» — со строчной буквы.
QString openModuleLabel(const std::u16string& title) {
    QString label = QStringLiteral("Открыть ") + toQString(title);
    if (label.size() > 8) {
        label[8] = label.at(8).toLower();
    }
    return label;
}

/// Иконка коллекции метаданных 1С по виду объекта: вид берётся из самой
/// конфигурации, поэтому дерево работает для любого набора коллекций.
QString cfCategoryIconName(const QString& typeTitle) {
    static const QHash<QString, QString> icons = {
        {QStringLiteral("Константа"), QStringLiteral("constant")},
        {QStringLiteral("Справочник"), QStringLiteral("catalog")},
        {QStringLiteral("Документ"), QStringLiteral("document")},
        {QStringLiteral("Нумератор"), QStringLiteral("documentNumerator")},
        {QStringLiteral("Журнал документов"), QStringLiteral("documentJournal")},
        {QStringLiteral("Перечисление"), QStringLiteral("enum")},
        {QStringLiteral("Отчет"), QStringLiteral("report")},
        {QStringLiteral("Обработка"), QStringLiteral("dataProcessor")},
        {QStringLiteral("План обмена"), QStringLiteral("exchangePlan")},
        {QStringLiteral("План счетов"), QStringLiteral("chartsOfAccount")},
        {QStringLiteral("План видов характеристик"), QStringLiteral("chartsOfCharacteristicType")},
        {QStringLiteral("План видов расчета"), QStringLiteral("chartsOfCalculationType")},
        {QStringLiteral("Регистр сведений"), QStringLiteral("informationRegister")},
        {QStringLiteral("Регистр накопления"), QStringLiteral("accumulationRegister")},
        {QStringLiteral("Регистр бухгалтерии"), QStringLiteral("accountingRegister")},
        {QStringLiteral("Регистр расчета"), QStringLiteral("calculationRegister")},
        {QStringLiteral("Последовательность"), QStringLiteral("sequence")},
        {QStringLiteral("Бизнес-процесс"), QStringLiteral("businessProcess")},
        {QStringLiteral("Задача"), QStringLiteral("task")},
        {QStringLiteral("Внешний источник данных"), QStringLiteral("externalDataSource")},
        {QStringLiteral("Общий модуль"), QStringLiteral("commonModule")},
        {QStringLiteral("Общая форма"), QStringLiteral("form")},
        {QStringLiteral("Общий макет"), QStringLiteral("template")},
        {QStringLiteral("Общая картинка"), QStringLiteral("picture")},
        {QStringLiteral("Общая команда"), QStringLiteral("command")},
        {QStringLiteral("Группа команд"), QStringLiteral("folder")},
        {QStringLiteral("Общий реквизит"), QStringLiteral("attribute")},
        {QStringLiteral("Роль"), QStringLiteral("role")},
        {QStringLiteral("Подсистема"), QStringLiteral("subsystem")},
        {QStringLiteral("Параметр сеанса"), QStringLiteral("sessionParameter")},
        {QStringLiteral("Функциональная опция"), QStringLiteral("filterCriteria")},
        {QStringLiteral("Параметр функциональной опции"), QStringLiteral("parameter")},
        {QStringLiteral("Определяемый тип"), QStringLiteral("common")},
        {QStringLiteral("Критерий отбора"), QStringLiteral("filterCriteria")},
        {QStringLiteral("Подписка на событие"), QStringLiteral("eventSubscription")},
        {QStringLiteral("Регламентное задание"), QStringLiteral("scheduledJob")},
        {QStringLiteral("Хранилище настроек"), QStringLiteral("settingsStorage")},
        {QStringLiteral("Стиль"), QStringLiteral("style")},
        {QStringLiteral("Элемент стиля"), QStringLiteral("style")},
        {QStringLiteral("Язык"), QStringLiteral("language")},
        {QStringLiteral("Интерфейс"), QStringLiteral("interfaces")},
        {QStringLiteral("HTTP-сервис"), QStringLiteral("http")},
        {QStringLiteral("Web-сервис"), QStringLiteral("ws")},
        {QStringLiteral("WS-ссылка"), QStringLiteral("wsLink")},
        {QStringLiteral("XDTO-пакет"), QStringLiteral("common")},
        {QStringLiteral("Бот"), QStringLiteral("bots")},
        {QStringLiteral("WebSocket-клиент"), QStringLiteral("ws")},
        {QStringLiteral("Сервис интеграции"), QStringLiteral("http")},
    };
    const auto found = icons.constFind(typeTitle);
    return found == icons.constEnd() ? QStringLiteral("common") : found.value();
}

QString cfSectionIconName(v8::metadata::cf::SectionKind kind) {
    switch (kind) {
    case v8::metadata::cf::SectionKind::Templates:
        return QStringLiteral("template");
    case v8::metadata::cf::SectionKind::Commands:
        return QStringLiteral("command");
    case v8::metadata::cf::SectionKind::TabularSections:
        return QStringLiteral("tabularSection");
    case v8::metadata::cf::SectionKind::Attributes:
        return QStringLiteral("attribute");
    case v8::metadata::cf::SectionKind::Forms:
        return QStringLiteral("form");
    case v8::metadata::cf::SectionKind::TabularAttributes:
        return QStringLiteral("column");
    case v8::metadata::cf::SectionKind::Dimensions:
        return QStringLiteral("dimension");
    case v8::metadata::cf::SectionKind::Resources:
        return QStringLiteral("resource");
    case v8::metadata::cf::SectionKind::AccountingFlags:
        return QStringLiteral("accountingFlag");
    case v8::metadata::cf::SectionKind::SubcontoFlags:
        return QStringLiteral("extDimensionAccountingFlag");
    case v8::metadata::cf::SectionKind::Values:
        return QStringLiteral("enum");
    case v8::metadata::cf::SectionKind::Columns:
    case v8::metadata::cf::SectionKind::JournalColumns:
        return QStringLiteral("column");
    }
    return QStringLiteral("common");
}

QString fillCheckingText(int value) {
    switch (value) {
    case 0:
        return QStringLiteral("не проверять");
    case 1:
        return QStringLiteral("ошибка");
    case 2:
        return QStringLiteral("предупреждение");
    default:
        return QStringLiteral("—");
    }
}

QString ensureFormSuffix(QString path) {
    if (!path.endsWith(QStringLiteral(".v8form"), Qt::CaseInsensitive)) {
        path += QStringLiteral(".v8form");
    }
    return path;
}

bool scheduleHasAllWeekDays(const std::vector<int>& days) {
    if (days.size() != 7) {
        return false;
    }
    for (std::size_t i = 0; i < days.size(); ++i) {
        if (days[i] != static_cast<int>(i) + 1) {
            return false;
        }
    }
    return true;
}

bool scheduleHasAllMonths(const std::vector<int>& months) {
    if (months.size() != 12) {
        return false;
    }
    for (std::size_t i = 0; i < months.size(); ++i) {
        if (months[i] != static_cast<int>(i) + 1) {
            return false;
        }
    }
    return true;
}

/// Сводит расписание к режиму диалога: 0 — каждые N секунд, 1 — ежедневно,
/// 2 — по дням недели, 3 — ежемесячно, 4 — сложное (диалог его не трогает).
int scheduleModeOf(const v8::metadata::ScheduledJobSchedule& schedule) {
    if (schedule.weekDayInMonth != 0 || schedule.weeksPeriod > 1 ||
        schedule.daysRepeatPeriod > 1 || schedule.repeatPause != 0 ||
        schedule.completionInterval != 0 || !schedule.completionTime.empty() ||
        !schedule.beginDate.empty() || !schedule.endDate.empty()) {
        return 4;
    }
    if (!scheduleHasAllMonths(schedule.months)) {
        return 4;
    }
    if (!schedule.beginTime.empty() && schedule.beginTime != schedule.endTime) {
        return 4;
    }
    if (schedule.dayInMonth > 0) {
        return scheduleHasAllWeekDays(schedule.weekDays) ? 3 : 4;
    }
    if (!scheduleHasAllWeekDays(schedule.weekDays)) {
        return 2;
    }
    if (schedule.repeatPeriodInDay > 0) {
        return schedule.beginTime.empty() ? 0 : 4;
    }
    return 1;
}

v8::metadata::ScheduledJobSchedule scheduleFromForm(const ScheduledJobForm& form) {
    v8::metadata::ScheduledJobSchedule schedule = v8::metadata::defaultScheduledJobSchedule();
    if (form.scheduleMode == 4) {
        return schedule;
    }
    schedule.repeatPeriodInDay = 0;
    const std::u16string time = form.time.toStdU16String();
    if (form.scheduleMode == 0) {
        schedule.repeatPeriodInDay = form.repeatSeconds;
    } else if (form.scheduleMode == 1) {
        schedule.beginTime = time;
        schedule.endTime = time;
    } else if (form.scheduleMode == 2) {
        schedule.weekDays.clear();
        for (const QString& day : form.weekDays) {
            bool ok = false;
            const int number = day.toInt(&ok);
            if (ok && number >= 1 && number <= 7) {
                schedule.weekDays.push_back(number);
            }
        }
        if (schedule.weekDays.empty()) {
            schedule.weekDays = {1, 2, 3, 4, 5, 6, 7};
        }
        schedule.beginTime = time;
        schedule.endTime = time;
    } else if (form.scheduleMode == 3) {
        schedule.dayInMonth = form.dayOfMonth;
        schedule.beginTime = time;
        schedule.endTime = time;
    }
    return schedule;
}

ScheduledJobForm scheduledJobFormOf(const v8::metadata::ScheduledJobInfo& info) {
    ScheduledJobForm form;
    form.name = toQString(info.name);
    form.synonym = toQString(info.synonym);
    form.comment = toQString(info.comment);
    form.key = toQString(info.key);
    form.description = toQString(info.description);
    form.method = toQString(info.method);
    form.use = info.use;
    form.predefined = info.predefined;
    form.restartCount = info.restartCountOnFailure;
    form.restartInterval = info.restartIntervalOnFailure;
    form.scheduleMode = scheduleModeOf(info.schedule);
    form.repeatSeconds =
        info.schedule.repeatPeriodInDay > 0 ? info.schedule.repeatPeriodInDay : 1800;
    form.time = info.schedule.beginTime.empty() ? QStringLiteral("00:00:00")
                                                : toQString(info.schedule.beginTime);
    form.weekDays.clear();
    for (const int day : info.schedule.weekDays) {
        form.weekDays << QString::number(day);
    }
    if (form.weekDays.isEmpty()) {
        form.weekDays << QStringLiteral("1") << QStringLiteral("2") << QStringLiteral("3")
                      << QStringLiteral("4") << QStringLiteral("5") << QStringLiteral("6")
                      << QStringLiteral("7");
    }
    form.dayOfMonth = info.schedule.dayInMonth > 0 ? info.schedule.dayInMonth : 1;
    return form;
}

/// Семантическое сравнение документа с тем, что читается из его же байтов:
/// `Document::operator==` сверяет ещё и сырые записи, а после правки они
/// пересобраны, поэтому для проверки записи сравнивается содержимое: строки,
/// заполнение и текст ячеек, объединения и области.
bool sameTemplateContent(const v8::mxl::Document& expected, const v8::mxl::Document& actual) {
    if (expected.rows.size() != actual.rows.size() ||
        expected.merges.size() != actual.merges.size() ||
        expected.namedAreas.size() != actual.namedAreas.size()) {
        return false;
    }
    for (std::size_t r = 0; r < expected.rows.size(); ++r) {
        const v8::mxl::Row& left = expected.rows[r];
        const v8::mxl::Row& right = actual.rows[r];
        if (left.index != right.index || left.format != right.format ||
            left.cells.size() != right.cells.size()) {
            return false;
        }
        for (std::size_t c = 0; c < left.cells.size(); ++c) {
            if (left.cells[c].first != right.cells[c].first) {
                return false;
            }
            const v8::mxl::Cell& leftCell = left.cells[c].second;
            const v8::mxl::Cell& rightCell = right.cells[c].second;
            if (leftCell.fill != rightCell.fill || leftCell.text != rightCell.text ||
                leftCell.language != rightCell.language ||
                leftCell.details != rightCell.details || leftCell.format != rightCell.format) {
                return false;
            }
        }
    }
    for (std::size_t i = 0; i < expected.merges.size(); ++i) {
        if (!(expected.merges[i] == actual.merges[i])) {
            return false;
        }
    }
    for (std::size_t i = 0; i < expected.namedAreas.size(); ++i) {
        const v8::mxl::NamedArea& left = expected.namedAreas[i];
        const v8::mxl::NamedArea& right = actual.namedAreas[i];
        if (left.name != right.name || left.type != right.type || left.left != right.left ||
            left.top != right.top || left.right != right.right || left.bottom != right.bottom) {
            return false;
        }
    }
    return true;
}

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setObjectName(QStringLiteral("mainWindow"));
    // Метка сборки в заголовке окна: рамка окна попадает в каждый снимок
    // экрана, поэтому по нему сразу видно, какая копия exe запущена — даже
    // когда строка состояния обрезана (ADR-0128).
    setWindowTitle(QStringLiteral("v8toolkit — Конфигуратор (M0) · %1").arg(v8::shell::buildTag()));
    resize(1280, 840);

    buildMenu();
    buildCentralWidget();
    createObjectInspectorDock();
    restoreUiState();
    populateEmptyTree();
    updateDesignerActions();

    statusBar()->setObjectName(QStringLiteral("mainStatus"));
    // Подпись сборки — первое, что нужно при разборе снимка экрана: по ней
    // видно, запущен ли свежий exe или соседняя старая сборка (ADR-0128).
    buildStatus_ =
        v8::shell::label(v8::shell::buildStamp(), v8::shell::LabelRole::Hint, statusBar());
    buildStatus_->setObjectName(QStringLiteral("statusBuild"));
    buildStatus_->setToolTip(QStringLiteral("%1\nФайл: %2")
                                 .arg(v8::shell::buildInfoLine(),
                                      QCoreApplication::applicationFilePath()));
    statusBar()->addPermanentWidget(buildStatus_);
    themeStatus_ = v8::shell::label(QString(), v8::shell::LabelRole::Hint, statusBar());
    themeStatus_->setObjectName(QStringLiteral("statusTheme"));
    statusBar()->addPermanentWidget(themeStatus_);

    applyAppearance(false);
    statusBar()->showMessage(texts::openFileStartupStatus());
    // QDockWidget, добавленный до первого show(), иногда остаётся свёрнутым;
    // после запуска цикла событий показываем панель сообщений внизу.  Если
    // раскладка восстановлена из настроек, высоту и видимость панели задаёт
    // она, а не этот стартовый показ (ADR-0167).
    QTimer::singleShot(0, this, [this] {
        if (outputDock_ == nullptr) {
            return;
        }
        if (uiStateRestored_) {
            if (outputDockAction_ != nullptr && !outputDockAction_->isChecked()) {
                outputDock_->hide();
            }
            return;
        }
        if (currentFormView() != nullptr) {
            // Форма уже открыта при старте: рабочему месту нужна высота под
            // предпросмотр.  Панель сообщений вернётся по команде или при
            // первой ошибке/сообщении (showMessagesDock()).
            outputDockHiddenForForm_ = true;
            outputDock_->hide();
            return;
        }
        outputDock_->show();
        resizeDocks({outputDock_}, {170}, Qt::Vertical);
    });
}

MainWindow::~MainWindow() {
    // При уничтожении MDI-подокон QMdiArea сообщает `currentChanged(-1)`, а
    // QDockWidget — `visibilityChanged`; обработчики этих сигналов обращаются к
    // полям окна, которые к этому моменту уже разрушены (обычные члены
    // уничтожаются до QObject-детей).  В Release это «просто работает», в
    // Debug падает на QHash внутри currentDesigner(), поэтому гасим сигналы
    // до того, как начнут разрушаться дочерние объекты (ADR-0167).
    if (tabs_ != nullptr) {
        tabs_->blockSignals(true);
    }
    for (QDockWidget* dock :
         {metadataDock_, structureDock_, objectInspectorDock_, outputDock_}) {
        if (dock != nullptr) {
            dock->blockSignals(true);
        }
    }
    if (objectInspector_ != nullptr) {
        objectInspector_->blockSignals(true);
    }
    // Конструктор при разрушении своего undo-стека ещё может сообщить
    // `titleChanged`/`dirtyChanged`; обработчики окна к этому моменту уже
    // недействительны.
    for (FormDesigner* designer : designerTabs_) {
        if (designer != nullptr) {
            designer->blockSignals(true);
        }
    }
    for (QPlainTextEdit* editor : moduleTabEditors_) {
        if (editor != nullptr) {
            editor->blockSignals(true);
        }
    }
}

void MainWindow::buildMenu() {
    menuBar()->setObjectName(QStringLiteral("mainMenuBar"));
    QMenu* fileMenu = menuBar()->addMenu(QStringLiteral("&Файл"));

    newFormAction_ = fileMenu->addAction(QStringLiteral("Новая форма"));
    newFormAction_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+N")));
    connect(newFormAction_, &QAction::triggered, this, [this] { newForm(); });

    openFormAction_ = fileMenu->addAction(QStringLiteral("Открыть форму…"));
    openFormAction_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+O")));
    connect(openFormAction_, &QAction::triggered, this, [this] { openFormDesignDialog(); });

    saveFormAction_ = fileMenu->addAction(QStringLiteral("Сохранить форму"));
    saveFormAction_->setShortcut(QKeySequence::Save);
    connect(saveFormAction_, &QAction::triggered, this, [this] { saveCurrentForm(); });

    saveModuleAction_ = fileMenu->addAction(QStringLiteral("Сохранить модуль"));
    saveModuleAction_->setShortcut(QKeySequence::Save);
    saveModuleAction_->setEnabled(false);
    connect(saveModuleAction_, &QAction::triggered, this, [this] { saveCurrentModule(); });
    saveFormAsAction_ = fileMenu->addAction(QStringLiteral("Сохранить форму как…"));
    connect(saveFormAsAction_, &QAction::triggered, this, [this] { saveCurrentFormAs(); });

    closeFormAction_ = fileMenu->addAction(QStringLiteral("Закрыть форму"));
    closeFormAction_->setShortcut(QKeySequence(QStringLiteral("Ctrl+W")));
    connect(closeFormAction_, &QAction::triggered, this, [this] { closeCurrentForm(); });

    // Макет MXL открывается и сохраняется файлом: правка в базе появится в P6
    // плана макетов, а без вкладки редактора проверить сетку нечем.
    fileMenu->addSeparator();
    newMxlAction_ = fileMenu->addAction(QStringLiteral("Новый макет"));
    newMxlAction_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+M")));
    connect(newMxlAction_, &QAction::triggered, this, [this] { newMxlDocument(); });
    openMxlAction_ = fileMenu->addAction(QStringLiteral("Открыть макет…"));
    openMxlAction_->setShortcut(QKeySequence(QStringLiteral("Ctrl+M")));
    connect(openMxlAction_, &QAction::triggered, this, [this] {
        const QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("Открыть макет"), QString(),
            QStringLiteral("Макеты 1С (*.mxl);;Все файлы (*)"));
        if (!path.isEmpty()) {
            openMxlFile(path);
        }
    });
    saveMxlAction_ = fileMenu->addAction(QStringLiteral("Сохранить макет"));
    saveMxlAction_->setEnabled(false);
    connect(saveMxlAction_, &QAction::triggered, this, [this] { saveCurrentMxl(); });
    saveMxlAsAction_ = fileMenu->addAction(QStringLiteral("Сохранить макет как…"));
    saveMxlAsAction_->setEnabled(false);
    connect(saveMxlAsAction_, &QAction::triggered, this, [this] { saveCurrentMxlAs(); });

    fileMenu->addSeparator();
    QAction* openAction = fileMenu->addAction(texts::openFileAction());
    openAction->setObjectName(QStringLiteral("openFileAction"));
    openAction->setStatusTip(texts::openFileStatusTip());
    openAction->setShortcut(QKeySequence::Open);
    connect(openAction, &QAction::triggered, this, [this] { openDatabase(); });
    // Файловая база 1С — это папка, поэтому её можно открыть и как папку.
    QAction* openFolderAction =
        fileMenu->addAction(QStringLiteral("Открыть папку файловой базы 1С…"));
    connect(openFolderAction, &QAction::triggered, this, [this] { openDatabaseFolder(); });
    // Пустую файловую базу конфигуратор создаёт сам, без платформы 1С
    // (ADR-0084): дальше в ней можно завести первый справочник или
    // конфигурацию.
    QAction* createAction = fileMenu->addAction(QStringLiteral("Создать базу…"));
    createAction->setShortcut(QKeySequence::New);
    connect(createAction, &QAction::triggered, this, [this] { createDatabase(); });
    fileMenu->addSeparator();
    QAction* openProcessingAction = fileMenu->addAction(texts::openExternalAction(false));
    openProcessingAction->setObjectName(QStringLiteral("openExternalProcessingAction"));
    openProcessingAction->setStatusTip(
        QStringLiteral("Открыть внешнюю обработку 1С (*.epf)"));
    connect(openProcessingAction, &QAction::triggered, this, [this] {
        openExternalObject(false);
    });
    QAction* openReportAction = fileMenu->addAction(texts::openExternalAction(true));
    openReportAction->setObjectName(QStringLiteral("openExternalReportAction"));
    openReportAction->setStatusTip(
        QStringLiteral("Открыть внешний отчёт 1С (*.erf)"));
    connect(openReportAction, &QAction::triggered, this, [this] {
        openExternalObject(true);
    });
    fileMenu->addSeparator();
    QAction* newProcessingAction =
        fileMenu->addAction(QStringLiteral("Создать внешнюю обработку…"));
    newProcessingAction->setObjectName(QStringLiteral("newExternalProcessingAction"));
    connect(newProcessingAction, &QAction::triggered, this, [this] { newExternalObject(false); });
    QAction* newReportAction = fileMenu->addAction(QStringLiteral("Создать внешний отчёт…"));
    newReportAction->setObjectName(QStringLiteral("newExternalReportAction"));
    connect(newReportAction, &QAction::triggered, this, [this] { newExternalObject(true); });
    fileMenu->addSeparator();
    QAction* exitAction = fileMenu->addAction(QStringLiteral("Выход"));
    connect(exitAction, &QAction::triggered, this, &QWidget::close);

    QMenu* editMenu = menuBar()->addMenu(QStringLiteral("&Правка"));
    undoFormAction_ = editMenu->addAction(QStringLiteral("Отменить"));
    undoFormAction_->setShortcut(QKeySequence::Undo);
    connect(undoFormAction_, &QAction::triggered, this, [this] {
        if (v8::mxledit::MxlEditor* editor = currentMxlEditor()) {
            editor->undo();
            return;
        }
        if (FormView* view = currentFormView()) {
            view->undo();
            return;
        }
        if (auto* designer = currentDesigner()) {
            designer->undo();
        }
    });
    redoFormAction_ = editMenu->addAction(QStringLiteral("Повторить"));
    redoFormAction_->setShortcut(QKeySequence::Redo);
    connect(redoFormAction_, &QAction::triggered, this, [this] {
        if (v8::mxledit::MxlEditor* editor = currentMxlEditor()) {
            editor->redo();
            return;
        }
        if (FormView* view = currentFormView()) {
            view->redo();
            return;
        }
        if (auto* designer = currentDesigner()) {
            designer->redo();
        }
    });
    deleteFormAction_ = editMenu->addAction(QStringLiteral("Удалить элемент"));
    connect(deleteFormAction_, &QAction::triggered, this, [this] {
        if (auto* designer = currentDesigner()) {
            designer->deleteSelected();
        }
    });
    duplicateFormAction_ = editMenu->addAction(QStringLiteral("Дублировать элемент"));
    duplicateFormAction_->setShortcut(QKeySequence(QStringLiteral("Ctrl+D")));
    connect(duplicateFormAction_, &QAction::triggered, this, [this] {
        if (auto* designer = currentDesigner()) {
            designer->duplicateSelected();
        }
    });
    editMenu->addSeparator();

    QAction* findAction = editMenu->addAction(QStringLiteral("Поиск в дереве"));
    findAction->setShortcut(QKeySequence::Find);
    connect(findAction, &QAction::triggered, this, [this] {
        // У активной формы ищут по её структуре: дерево метаданных в этот
        // момент не то, что нужно пользователю (ADR-0168).
        if (FormDesigner* designer = currentDesigner()) {
            designer->focusStructureSearch();
            return;
        }
        if (FormView* view = currentFormView()) {
            view->focusStructureSearch();
            return;
        }
        if (treeFilter_ == nullptr) {
            return;
        }
        treeFilter_->setFocus();
        treeFilter_->selectAll();
    });
    QAction* resetFilterAction = editMenu->addAction(QStringLiteral("Сбросить фильтр дерева"));
    resetFilterAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+F")));
    connect(resetFilterAction, &QAction::triggered, this, [this] {
        if (FormDesigner* designer = currentDesigner()) {
            designer->clearStructureFilter();
            return;
        }
        if (FormView* view = currentFormView()) {
            view->clearStructureFilter();
            return;
        }
        if (treeFilter_ != nullptr) {
            treeFilter_->clear();
        }
    });

    QMenu* viewMenu = menuBar()->addMenu(QStringLiteral("&Вид"));

    inspectorDockAction_ = viewMenu->addAction(QStringLiteral("Инспектор объектов"));
    inspectorDockAction_->setCheckable(true);
    inspectorDockAction_->setChecked(true);
    connect(inspectorDockAction_, &QAction::toggled, this, [this](bool checked) {
        if (objectInspectorDock_ != nullptr) {
            objectInspectorDock_->setVisible(checked);
        }
    });
    metadataDockAction_ = viewMenu->addAction(QStringLiteral("Объекты метаданных"));
    metadataDockAction_->setCheckable(true);
    metadataDockAction_->setChecked(true);
    connect(metadataDockAction_, &QAction::toggled, this, [this](bool checked) {
        if (metadataDock_ != nullptr) {
            metadataDock_->setVisible(checked);
        }
    });
    structureDockAction_ = viewMenu->addAction(QStringLiteral("Структура формы"));
    structureDockAction_->setCheckable(true);
    structureDockAction_->setChecked(true);
    structureDockAction_->setToolTip(
        QStringLiteral("Показывать дерево элементов: в рабочем месте формы это "
                       "встроенная левая колонка, у конструктора .v8form — "
                       "отдельная док-панель"));
    connect(structureDockAction_, &QAction::toggled, this, [this](bool checked) {
        if (FormView* view = currentFormView()) {
            view->setStructurePanelVisible(checked);
            return;
        }
        if (structureDock_ != nullptr) {
            structureDock_->setVisible(checked);
        }
    });
    outputDockAction_ = viewMenu->addAction(QStringLiteral("Сообщения"));
    outputDockAction_->setCheckable(true);
    outputDockAction_->setChecked(true);
    connect(outputDockAction_, &QAction::toggled, this, [this](bool checked) {
        if (outputDock_ != nullptr) {
            outputDock_->setVisible(checked);
        }
    });
    viewMenu->addSeparator();
    QMenu* themesMenu = viewMenu->addMenu(QStringLiteral("Гамма формы"));
    auto* themesGroup = new QActionGroup(this);
    themesGroup->setExclusive(true);
    for (const v8::formui::Theme& theme : v8::formui::themes()) {
        QAction* action = themesMenu->addAction(theme.name);
        action->setCheckable(true);
        action->setChecked(theme.id == v8::formui::currentTheme().id);
        const QString id = theme.id;
        connect(action, &QAction::triggered, this, [this, id] { chooseFormTheme(id); });
        themesGroup->addAction(action);
        themeActions_.insert(id, action);
    }

    // Стиля интерфейса больше нет: оболочка собрана на Qlementine (ADR-0124),
    // а оформление меняется светлой/тёмной половиной и гаммой формы.

    viewMenu->addSeparator();
    QAction* treeSpacingAction = viewMenu->addAction(QStringLiteral("Интервал в дереве…"));
    connect(treeSpacingAction, &QAction::triggered, this, [this] {
        bool accepted = false;
        const int value = QInputDialog::getInt(
            this, QStringLiteral("Дерево метаданных"),
            QStringLiteral("Высота строки, px (18–44):"), v8::shell::treeRowHeight(), 18, 44, 1,
            &accepted);
        if (!accepted) {
            return;
        }
        v8::shell::setTreeRowHeight(value, true);
        if (tree_ != nullptr) {
            tree_->doItemsLayout();
            tree_->viewport()->update();
        }
        appendOutput(QStringLiteral("Высота строки дерева: %1 px").arg(value));
    });

    // Все команды окна — в одном пункте меню «Конфигуратор» (ADR-0169): в
    // командной панели они отнимали строку у документов, а меню «Конфигурация»
    // держало только три из них.  Порядок пунктов повторяет прежнюю панель.
    QMenu* configuratorMenu = menuBar()->addMenu(QStringLiteral("&Конфигуратор"));
    QAction* runAction = configuratorMenu->addAction(QStringLiteral("Выполнить модуль"));
    runAction->setShortcut(QKeySequence(Qt::Key_F5));
    connect(runAction, &QAction::triggered, this, [this] { runModule(); });

    QAction* checkAction = configuratorMenu->addAction(QStringLiteral("Проверить синтаксис"));
    checkAction->setShortcut(QKeySequence(Qt::Key_F7));
    connect(checkAction, &QAction::triggered, this, [this] { checkModule(); });

    configuratorMenu->addSeparator();
    updateDbAction_ = configuratorMenu->addAction(
        QStringLiteral("Обновить конфигурацию базы данных"));
    updateDbAction_->setEnabled(false);
    updateDbAction_->setToolTip(
        QStringLiteral("Применить неприменённую конфигурацию: перестроит таблицы так же, "
                       "как «Обновить конфигурацию базы данных» в 1С"));
    connect(updateDbAction_, &QAction::triggered, this, [this] {
        QString error;
        if (!updateDatabaseConfiguration(&error)) {
            QMessageBox::warning(this, QStringLiteral("Обновление конфигурации"), error);
        }
    });

    configuratorMenu->addSeparator();
    QAction* galleryAction =
        configuratorMenu->addAction(QStringLiteral("Галерея элементов управления"));
    galleryAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+G")));
    connect(galleryAction, &QAction::triggered, this, [this] { openControlGallery(); });

    // Тема — здесь же: кнопка в шапке убрана, и переключение половины
    // оформления живёт пунктом меню с тем же ярлыком (ADR-0169).
    configuratorMenu->addSeparator();
    darkAction_ = configuratorMenu->addAction(QStringLiteral("Тёмное оформление"));
    darkAction_->setObjectName(QStringLiteral("darkAppearanceAction"));
    darkAction_->setCheckable(true);
    darkAction_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+D")));
    connect(darkAction_, &QAction::triggered, this, [this] { toggleAppearance(); });

    QMenu* serviceMenu = menuBar()->addMenu(QStringLiteral("&Сервис"));
    serviceMenu->setToolTipsVisible(true);
    QAction* launchConfigurator =
        serviceMenu->addAction(QStringLiteral("Запустить Конфигуратор 1С"));
    QAction* launchThinClient =
        serviceMenu->addAction(QStringLiteral("Запустить Тонкий клиент"));
    QAction* launchThickClient =
        serviceMenu->addAction(QStringLiteral("Запустить Толстый клиент"));
    launchConfigurator->setToolTip(
        QStringLiteral("1cv8.exe DESIGNER /F <открытая база>"));
    launchThinClient->setToolTip(
        QStringLiteral("1cv8c.exe ENTERPRISE /F <открытая база>"));
    launchThickClient->setToolTip(
        QStringLiteral("1cv8.exe ENTERPRISE /F <открытая база>"));
    connect(launchConfigurator, &QAction::triggered, this, [this] {
        launchPlatform(PlatformLaunch::Configurator);
    });
    connect(launchThinClient, &QAction::triggered, this, [this] {
        launchPlatform(PlatformLaunch::ThinClient);
    });
    connect(launchThickClient, &QAction::triggered, this, [this] {
        launchPlatform(PlatformLaunch::ThickClient);
    });
    serviceMenu->addSeparator();
    QMenu* versionMenu = serviceMenu->addMenu(QStringLiteral("Версия 1С"));
    buildPlatformVersionMenu(versionMenu);
    connect(serviceMenu, &QMenu::aboutToShow, this,
            [this, launchConfigurator, launchThinClient, launchThickClient] {
                const bool hasBase =
                    !cfPath_.isEmpty() &&
                    !CatalogCreate::databasePath(
                         std::filesystem::path(cfPath_.toStdU16String()))
                         .empty();
                launchConfigurator->setEnabled(hasBase);
                launchThinClient->setEnabled(hasBase);
                launchThickClient->setEnabled(hasBase);
            });

    QMenu* windowMenu = menuBar()->addMenu(QStringLiteral("&Окно"));
    QAction* cascadeAction = windowMenu->addAction(QStringLiteral("Каскадом"));
    connect(cascadeAction, &QAction::triggered, this, [this] {
        if (tabs_ != nullptr) {
            tabs_->cascadeSubWindows();
        }
    });
    QAction* tileAction = windowMenu->addAction(QStringLiteral("Мозаикой"));
    connect(tileAction, &QAction::triggered, this, [this] {
        if (tabs_ != nullptr) {
            tabs_->tileSubWindows();
        }
    });
    QAction* nextWindowAction = windowMenu->addAction(QStringLiteral("Следующее окно"));
    nextWindowAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Tab")));
    connect(nextWindowAction, &QAction::triggered, this, [this] {
        if (tabs_ != nullptr) {
            tabs_->activateNextSubWindow();
        }
    });
    windowMenu->addSeparator();

    QMenu* helpMenu = menuBar()->addMenu(QStringLiteral("&Справка"));
    QAction* aboutAction = helpMenu->addAction(QStringLiteral("О программе"));
    connect(aboutAction, &QAction::triggered, this, [this] {
        QMessageBox::about(
            this, QStringLiteral("О программе"),
            QStringLiteral("<b>v8toolkit</b> — открытое ядро платформы в духе 1С.<br>"
                           "Версия %1<br>%2<br><br>"
                           "M0: дерево метаданных, формы и макеты из базы, редактор модуля,<br>"
                           "интерпретатор подмножества BSL, галерея контролов формы,<br>"
                           "светлая и тёмная темы.<br>"
                           "Язык: C++20, Qt 6. Лицензия: MIT.")
                .arg(QCoreApplication::applicationVersion(), v8::shell::buildStamp()));
    });
}

void MainWindow::buildCentralWidget() {
    auto* root = new QWidget(this);
    root->setObjectName(QStringLiteral("contentRoot"));
    auto* rootLayout = new QVBoxLayout(root);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    auto* content = new QWidget(root);
    auto* contentLayout = new QVBoxLayout(content);
    const int contentPad = v8::shell::spacing();
    contentLayout->setContentsMargins(contentPad + 4, contentPad, contentPad + 4, contentPad);
    contentLayout->setSpacing(0);

    metadataDock_ = new QDockWidget(QStringLiteral("Объекты метаданных"), this);
    metadataDock_->setObjectName(QStringLiteral("metadataDock"));
    metadataDock_->setAllowedAreas(Qt::AllDockWidgetAreas);
    metadataDock_->setFeatures(QDockWidget::DockWidgetMovable |
                               QDockWidget::DockWidgetFloatable |
                               QDockWidget::DockWidgetClosable);
    metadataDock_->setMinimumWidth(300);

    navPanel_ = new QWidget(content);
    auto* left = navPanel_;
    left->setObjectName(QStringLiteral("navPanel"));
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(8, 8, 8, 6);
    leftLayout->setSpacing(5);

    treeFilter_ = new QLineEdit(left);
    treeFilter_->setObjectName(QStringLiteral("treeFilter"));
    treeFilter_->setPlaceholderText(QStringLiteral("Поиск по объектам и реквизитам…"));
    treeFilter_->setClearButtonEnabled(true);
    treeFilter_->setMinimumHeight(28);

    // Метка раскрытия рисует сам виджет: таблица стилей гасит штатную стрелку
    // Qt, и без неё ветка с объектами не отличается от пустой.
    tree_ = new v8::shell::MetadataTree(left);
    tree_->setObjectName(QStringLiteral("metadataTree"));
    tree_->setHeaderHidden(true);
    tree_->setMinimumWidth(260);
    tree_->setIconSize(QSize(16, 16));
    tree_->setUniformRowHeights(true);
    tree_->setItemDelegate(new TreeRowDelegate(tree_));
    tree_->setFrameShape(QFrame::NoFrame);

    treeHint_ = new QLabel(left);
    treeHint_->setObjectName(QStringLiteral("navHint"));
    treeHint_->setWordWrap(true);

    leftLayout->addWidget(treeFilter_);
    leftLayout->addWidget(tree_, 1);
    leftLayout->addWidget(treeHint_);

    connect(treeFilter_, &QLineEdit::textChanged, this,
            [this](const QString& text) { applyTreeFilter(text); });

    // Правая кнопка на корне открывает корневые модули, как в 1С.
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tree_, &QTreeWidget::customContextMenuRequested, this,
            &MainWindow::showTreeContextMenu);

    // Двойной клик (и Enter) по общему модулю открывает его текст: у общего
    // модуля нет ни состава, ни свойств, которые стоило бы показать, — 1С тоже
    // показывает редактор модуля (ADR-0017).  Действие выполняется следующим
    // тиком: открытие формы или модуля строит подокно и меняет фокус, а внутри
    // обработчика двойного клика Qt ещё держит строки модели — Debug-сборка
    // падала на этом с assert «QList::at: index out of range».
    connect(tree_, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) {
        if (item == nullptr || tree_ == nullptr) {
            return;
        }
        const QPersistentModelIndex index = tree_->indexFromItem(item);
        if (!index.isValid()) {
            return;
        }
        QTimer::singleShot(0, this, [this, index]() {
            if (!index.isValid() || tree_ == nullptr) {
                return;
            }
            if (QTreeWidgetItem* target = tree_->itemFromIndex(index)) {
                activateCfObject(target);
            }
        });
    });

    tabs_ = new DocumentArea(content);
    tabs_->setObjectName(QStringLiteral("documentArea"));

    moduleTab_ = new QWidget(tabs_);
    auto* moduleLayout = new QVBoxLayout(moduleTab_);
    moduleLayout->setContentsMargins(0, 0, 0, 0);
    moduleLayout->setSpacing(0);

    editor_ = new BslEditor(moduleTab_);
    editor_->setObjectName(QStringLiteral("moduleEditor"));
    QFont editorFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    editorFont.setPointSize(11);
    editor_->setFont(editorFont);
    editor_->setTabStopDistance(QFontMetricsF(editorFont).horizontalAdvance(QLatin1Char(' ')) * 4);
    editor_->setLineWrapMode(QPlainTextEdit::NoWrap);
    editor_->setPlaceholderText(QStringLiteral("Модуль не открыт"));
    moduleLayout->addWidget(editor_);

    propertiesStack_ = new QStackedWidget(this);
    properties_ = new QTableWidget(0, 2, propertiesStack_);
    properties_->setObjectName(QStringLiteral("propertiesTable"));
    properties_->setHorizontalHeaderLabels(
        {QStringLiteral("Свойство"), QStringLiteral("Значение")});
    properties_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    properties_->horizontalHeader()->setStretchLastSection(true);
    properties_->horizontalHeader()->setFixedHeight(34);
    properties_->verticalHeader()->setVisible(false);
    properties_->verticalHeader()->setDefaultSectionSize(30);
    properties_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    properties_->setSelectionBehavior(QAbstractItemView::SelectRows);
    properties_->setAlternatingRowColors(true);
    properties_->setShowGrid(false);
    // Выбранный объект метаданных показывает палитру свойств, остальные узлы
    // дерева — плоскую таблицу сведений (ADR-0018).
    objectPalette_ = new ObjectPalette(propertiesStack_);
    propertiesStack_->addWidget(properties_);
    propertiesStack_->addWidget(objectPalette_);

    outputTab_ = new QWidget(this);
    auto* outputLayout = new QVBoxLayout(outputTab_);
    outputLayout->setContentsMargins(0, 0, 0, 0);
    output_ = new QPlainTextEdit(outputTab_);
    output_->setObjectName(QStringLiteral("outputView"));
    output_->setReadOnly(true);
    output_->setFont(editorFont);
    output_->setMinimumHeight(80);
    outputLayout->addWidget(output_);

    tabs_->addTab(moduleTab_, QStringLiteral("Модуль"));

    outputDock_ = new QDockWidget(QStringLiteral("Сообщения"), this);
    outputDock_->setObjectName(QStringLiteral("outputDock"));
    outputDock_->setAllowedAreas(Qt::AllDockWidgetAreas);
    outputDock_->setFeatures(QDockWidget::DockWidgetMovable |
                             QDockWidget::DockWidgetFloatable |
                             QDockWidget::DockWidgetClosable);
    auto* outputCard = new v8::shell::Card();
    outputCard->layout()->setContentsMargins(v8::shell::spacing() / 2,
                                             v8::shell::spacing() / 2,
                                             v8::shell::spacing() / 2,
                                             v8::shell::spacing() / 2);
    outputCard->layout()->addWidget(outputTab_);
    outputDock_->setWidget(outputCard);
    outputDock_->setMinimumHeight(140);
    addDockWidget(Qt::BottomDockWidgetArea, outputDock_);
    resizeDocks({outputDock_}, {160}, Qt::Vertical);

    connect(outputDock_, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (outputDockAction_ != nullptr && outputDockAction_->isChecked() != visible) {
            const QSignalBlocker blocker(outputDockAction_);
            outputDockAction_->setChecked(visible);
        }
    });

    connect(tabs_, &DocumentArea::currentChanged, this, [this](int) {
        QWidget* current = tabs_->currentWidget();
        if (moduleTabEditors_.contains(current)) {
            lastModuleTab_ = current;
        }
        updateDesignerActions();
    });

    connect(tabs_, &DocumentArea::tabCloseRequested, this, [this](QWidget* widget) {
        if (widget == nullptr || widget == moduleTab_) {
            return;
        }
        if (v8::mxledit::MxlEditor* editor = mxlEditors_.value(widget)) {
            // Редактор макета проверяет несохранённые правки сам: файл может
            // быть не выбран ни разу.
            if (!maybeCloseMxlEditor(editor)) {
                return;
            }
            const int index = tabs_->indexOf(widget);
            if (index >= 0) {
                tabs_->removeTab(index);
            }
            for (auto it = contentTabs_.begin(); it != contentTabs_.end(); ++it) {
                if (it.value() == widget) {
                    contentTabs_.erase(it);
                    break;
                }
            }
            mxlEditors_.remove(widget);
            baseTemplates_.remove(editor);
            detachDocumentPanels(widget);
            widget->deleteLater();
            updateDesignerActions();
            updateDocumentPanels();
            return;
        }
        if (FormDesigner* designer = designerTabs_.value(widget)) {
            // Для формы закрытие идёт через общий Дизайнер: он проверит
            // несохранённые правки и удалит документ сам.
            closeDesigner(designer);
            return;
        }
        for (auto it = moduleTabs_.cbegin(); it != moduleTabs_.cend(); ++it) {
            if (it.value() == widget) {
                const int index = tabs_->indexOf(widget);
                if (index >= 0) {
                    tabs_->removeTab(index);
                }
                moduleTabs_.remove(it.key());
                moduleTabEditors_.remove(widget);
                moduleBindings_.remove(widget);
                moduleDirty_.remove(widget);
                widget->deleteLater();
                updateDesignerActions();
                return;
            }
        }
        for (auto it = contentTabs_.cbegin(); it != contentTabs_.cend(); ++it) {
            if (it.value() == widget) {
                if (auto* view = dynamic_cast<FormView*>(widget);
                    view != nullptr && !maybeCloseFormView(view)) {
                    return;
                }
                const int index = tabs_->indexOf(widget);
                if (index >= 0) {
                    tabs_->removeTab(index);
                }
                contentTabs_.remove(it.key());
                detachDocumentPanels(widget);
                widget->deleteLater();
                updateDesignerActions();
                updateDocumentPanels();
                return;
            }
        }
    });

    // Панель метаданных — карточка Qlementine: фон Main1 со скруглением и
    // рамкой темы, а заголовок дока рисует сам стиль.
    auto* navCard = new v8::shell::Card();
    navCard->layout()->setContentsMargins(v8::shell::spacing(), v8::shell::spacing(),
                                          v8::shell::spacing(), v8::shell::spacing());
    navCard->layout()->addWidget(navPanel_);
    metadataDock_->setWidget(navCard);
    addDockWidget(Qt::LeftDockWidgetArea, metadataDock_);
    contentLayout->addWidget(tabs_, 1);
    rootLayout->addWidget(content, 1);

    setCentralWidget(root);

    connect(tree_, &QTreeWidget::itemSelectionChanged, this, [this] {
        if (cfReader_ != nullptr) {
            showCfProperties(tree_->currentItem());
            return;
        }
        // База не открыта: корень, «Общие» и стандартные ветки показывают
        // то, что известно без базы (ADR-0082).
        showEmptyTreeProperties(tree_->currentItem());
    });

    connect(tree_, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
        if (cfReader_ == nullptr || item == nullptr || tree_ == nullptr) {
            return;
        }
        if (item->data(0, NodeKindRole).toInt() != static_cast<int>(TreeNodeKind::Object) ||
            !item->data(0, CategoryIndexRole).isValid()) {
            return;
        }
        // Состав строим следующим тиком, уже после того как Qt закончил
        // раскрытие: удалять заглушку и добавлять десятки узлов прямо в
        // обработчике itemExpanded нельзя — строки модели оказываются
        // несогласованными, и Debug-сборка падала с assert «QList::at: index
        // out of range» в qtbase при двойном клике в дереве.
        const QPersistentModelIndex index = tree_->indexFromItem(item);
        if (!index.isValid()) {
            return;
        }
        QTimer::singleShot(0, this, [this, index]() {
            if (!index.isValid() || tree_ == nullptr) {
                return;
            }
            if (QTreeWidgetItem* target = tree_->itemFromIndex(index)) {
                loadCfSections(target);
            }
        });
    });
}

void MainWindow::createFormStructureDock() {
    structureDock_ = new QDockWidget(QStringLiteral("Структура формы"), this);
    structureDock_->setObjectName(QStringLiteral("formStructureDock"));
    structureDock_->setAllowedAreas(Qt::AllDockWidgetAreas);
    structureDock_->setFeatures(QDockWidget::DockWidgetMovable |
                                QDockWidget::DockWidgetFloatable |
                                QDockWidget::DockWidgetClosable);
    structureDock_->setToolTip(
        QStringLiteral("Дерево элементов формы и палитра конструктора. "
                       "Панель отстыковывается: «Структура формы» перетаскивается "
                       "в отдельное окно"));

    structureStack_ = new QStackedWidget(this);
    structureStack_->setObjectName(QStringLiteral("formStructureStack"));
    auto* structureCard = new v8::shell::Card();
    structureCard->layout()->setContentsMargins(v8::shell::spacing(),
                                                v8::shell::spacing(),
                                                v8::shell::spacing(),
                                                v8::shell::spacing());
    structureCard->layout()->addWidget(structureStack_);
    structureDock_->setWidget(structureCard);
    structureDock_->setMinimumWidth(280);
    addDockWidget(Qt::LeftDockWidgetArea, structureDock_);
    // Дерево метаданных и структура формы делят левую область закладками:
    // в 1С это отдельные панели, но окно 1280 px не выдерживает двух колонок.
    if (metadataDock_ != nullptr) {
        tabifyDockWidget(metadataDock_, structureDock_);
    }
    // Закладки доков слева — сверху, как в остальном окне: вертикальную
    // полосу закладок Qlementine рисует зеркально, и подписи «Объекты
    // метаданных» / «Структура формы» читались перевёрнутыми.
    setTabPosition(Qt::LeftDockWidgetArea, QTabWidget::North);
    structureDock_->hide();

    connect(structureDock_, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (structureDockAction_ != nullptr && structureDockAction_->isChecked() != visible) {
            const QSignalBlocker blocker(structureDockAction_);
            structureDockAction_->setChecked(visible);
        }
    });
}

void MainWindow::attachDocumentPanels(QWidget* document, QWidget* structure) {
    if (document == nullptr) {
        return;
    }
    if (structure != nullptr && structureStack_ != nullptr) {
        structureStack_->addWidget(structure);
        structurePages_.insert(document, structure);
    }
    // Своя панель свойств есть только у конструктора: форма из базы
    // показывает свойства в общем ObjectInspector.
    if (FormDesigner* designer = designerTabs_.value(document, nullptr)) {
        if (FormInspector* inspector = designer->formInspector()) {
            if (objectInspectorStack_ != nullptr) {
                objectInspectorStack_->addWidget(inspector);
                documentInspectorPages_.insert(document, inspector);
            }
        }
    }
}

void MainWindow::detachDocumentPanels(QWidget* document) {
    if (document == nullptr) {
        return;
    }
    if (QWidget* structure = structurePages_.take(document)) {
        if (structureStack_ != nullptr) {
            structureStack_->removeWidget(structure);
        }
        structure->deleteLater();
    }
    if (QWidget* inspector = documentInspectorPages_.take(document)) {
        if (objectInspectorStack_ != nullptr) {
            objectInspectorStack_->removeWidget(inspector);
        }
        inspector->deleteLater();
    }
}

void MainWindow::updateDocumentPanels() {
    QWidget* current = (tabs_ != nullptr) ? tabs_->currentWidget() : nullptr;
    FormView* formView = dynamic_cast<FormView*>(current);
    const bool isForm = formView != nullptr;
    const bool wasForm = dynamic_cast<FormView*>(lastPanelDocument_) != nullptr;
    lastPanelDocument_ = current;
    if (isForm && !wasForm) {
        // В форме сейчас две панели дерева (объекты метаданных и встроенная
        // структура), поэтому оставляем только рабочее место.  Пункт «Вид»
        // по-прежнему может вернуть док или сообщения; выбор пользователя не
        // сбрасывается, пока он остаётся на этой форме.
        if (metadataDock_ != nullptr && metadataDock_->isVisible()) {
            metadataDockHiddenForForm_ = true;
            metadataDock_->hide();
        }
        if (structureDock_ != nullptr && structureDock_->isVisible()) {
            structureDockHiddenForForm_ = true;
            structureDock_->hide();
        }
        if (outputDock_ != nullptr && outputDock_->isVisible() && output_ != nullptr &&
            output_->toPlainText().isEmpty()) {
            outputDockHiddenForForm_ = true;
            outputDock_->hide();
        }
    } else if (!isForm && wasForm) {
        if (metadataDockHiddenForForm_) {
            metadataDockHiddenForForm_ = false;
            if (metadataDock_ != nullptr) {
                metadataDock_->show();
            }
        }
        if (outputDockHiddenForForm_) {
            outputDockHiddenForForm_ = false;
            if (outputDock_ != nullptr) {
                outputDock_->show();
            }
        }
    }
    QWidget* structure =
        (current != nullptr) ? structurePages_.value(current, nullptr) : nullptr;

    if (structure != nullptr && structureStack_ != nullptr) {
        structureStack_->setCurrentWidget(structure);
        if (structureDock_ != nullptr) {
            if (structureDock_->isHidden() &&
                (structureDockAction_ == nullptr || structureDockAction_->isChecked() ||
                 structureDockHiddenForForm_)) {
                structureDock_->show();
            }
            structureDockHiddenForForm_ = false;
            structureDock_->raise();
        }
    } else if (metadataDock_ != nullptr && !isForm) {
        // У документа без структуры (модуль, макет) — снова дерево метаданных.
        metadataDock_->raise();
    }
    if (isForm) {
        // У FormView структура встроена в рабочую область.  Старый док нужен
        // только JSON-конструктору; скрываем его, а пункт «Вид → Структура
        // формы» переключает встроенную левую колонку.
        if (structureDock_ != nullptr && structureDock_->isVisible()) {
            structureDockHiddenForForm_ = true;
            structureDock_->hide();
        }
        if (structureDockAction_ != nullptr) {
            const QSignalBlocker blocker(structureDockAction_);
            structureDockAction_->setChecked(formView->isStructurePanelVisible());
        }
    }
    updateObjectInspectorForCurrentTab();
}

void MainWindow::createObjectInspectorDock() {
    // Панели формы нужны и документу, и инспектору: создаём левый док первым,
    // чтобы updateDocumentPanels одинаково работал до и после открытия формы.
    createFormStructureDock();
    objectInspector_ = new ObjectInspector(this);
    objectInspectorStack_ = new QStackedWidget(this);
    objectInspectorStack_->addWidget(objectInspector_);
    objectInspectorStack_->addWidget(propertiesStack_);
    objectInspectorStack_->setCurrentWidget(objectInspector_);
    objectInspectorDock_ = new QDockWidget(QStringLiteral("Инспектор объектов"), this);
    objectInspectorDock_->setObjectName(QStringLiteral("objectInspectorDock"));
    objectInspectorDock_->setAllowedAreas(Qt::AllDockWidgetAreas);
    objectInspectorDock_->setFeatures(QDockWidget::DockWidgetMovable |
                                      QDockWidget::DockWidgetFloatable |
                                      QDockWidget::DockWidgetClosable);
    auto* inspectorCard = new v8::shell::Card();
    inspectorCard->layout()->setContentsMargins(v8::shell::spacing(),
                                                v8::shell::spacing(),
                                                v8::shell::spacing(),
                                                v8::shell::spacing());
    inspectorCard->layout()->addWidget(objectInspectorStack_);
    objectInspectorDock_->setWidget(inspectorCard);
    objectInspectorDock_->setMinimumWidth(380);
    addDockWidget(Qt::RightDockWidgetArea, objectInspectorDock_);
    objectInspectorDock_->hide();

    connect(metadataDock_, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (metadataDockAction_ != nullptr && metadataDockAction_->isChecked() != visible) {
            const QSignalBlocker blocker(metadataDockAction_);
            metadataDockAction_->setChecked(visible);
        }
    });
    connect(objectInspectorDock_, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (inspectorDockAction_ != nullptr && inspectorDockAction_->isChecked() != visible) {
            const QSignalBlocker blocker(inspectorDockAction_);
            inspectorDockAction_->setChecked(visible);
        }
    });
    connect(objectInspector_, &ObjectInspector::propertyChanged, this,
            [this](const QString& key, const QVariant& value) {
                if (FormView* view = currentFormView()) {
                    view->applyExternalInspectorProperty(key, value);
                }
            });
    connect(objectInspector_, &ObjectInspector::eventHandlerChanged, this,
            [this](const QString& name, const QString& handler) {
                if (FormView* view = currentFormView()) {
                    view->applyExternalInspectorEvent(name, handler);
                }
            });
    connect(objectInspector_, &ObjectInspector::saveRequested, this, [this] {
        if (FormView* view = currentFormView()) {
            view->saveExternalInspector();
        }
    });
    connect(objectInspector_, &ObjectInspector::revertRequested, this, [this] {
        if (FormView* view = currentFormView()) {
            view->revertExternalInspector();
        }
    });
    connect(objectInspector_, &ObjectInspector::objectChanged, this, [this](const QString& name) {
        if (objectInspectorDock_ == nullptr) {
            return;
        }
        objectInspectorDock_->setWindowTitle(
            name.isEmpty() ? QStringLiteral("Инспектор объектов")
                           : QStringLiteral("Свойства: ") + name);
    });
    connect(tabs_, &DocumentArea::currentChanged, this, [this](int) {
        updateDocumentPanels();
    });
}

FormView* MainWindow::currentFormView() const {
    if (tabs_ == nullptr) {
        return nullptr;
    }
    return dynamic_cast<FormView*>(tabs_->currentWidget());
}

QPixmap MainWindow::grabOpenFormPreview() const {
    if (FormView* view = currentFormView()) {
        return view->grabPreview();
    }
    return QPixmap();
}

QString MainWindow::dumpOpenFormPreviewGeometry() const {
    if (FormView* view = currentFormView()) {
        return view->previewGeometryDump();
    }
    return QString();
}

QString MainWindow::dumpOpenFormModel() const {
    if (FormView* view = currentFormView()) {
        return view->formModelDump();
    }
    return QString();
}

bool MainWindow::openFormPreviewMenu(const QString& label) {
    if (FormView* view = currentFormView()) {
        return view->openPreviewMenu(label);
    }
    return false;
}

QPixmap MainWindow::grabOpenFormPreviewMenu() const {
    if (FormView* view = currentFormView()) {
        return view->grabPreviewMenu();
    }
    return QPixmap();
}

QString MainWindow::dumpOpenFormPreviewMenu() const {
    if (FormView* view = currentFormView()) {
        return view->previewMenuDump();
    }
    return QString();
}

QPixmap MainWindow::formPicturePixmap(const std::u16string& reference) {
    const QString token = toQString(reference);
    // Стандартные пиктограммы платформы (`StdPicture.Print`) растром не
    // хранятся: их рисует значок палитры, поэтому здесь только общие картинки.
    if (!token.startsWith(QStringLiteral("CommonPicture."))) {
        return {};
    }
    const auto cached = formPictureCache_.constFind(token);
    if (cached != formPictureCache_.constEnd()) {
        return *cached;
    }
    QPixmap pixmap;
    if (cfReader_ != nullptr) {
        QString key = token.mid(int(std::char_traits<char>::length("CommonPicture.")));
        QString guid;
        if (key.contains(QLatin1Char('-')) && key.size() >= 36) {
            guid = key;
        }
        // Имя и GUID ходят в одну сторону: двоичная форма даёт GUID, XML —
        // имя, а payload лежит по GUID.
        for (const auto& entry : pictureNames_) {
            if (guid.isEmpty() &&
                v8::base::equalsIgnoreCase(entry.second, key.toStdU16String())) {
                guid = toQString(entry.first);
            }
            if (!guid.isEmpty() &&
                v8::base::equalsIgnoreCase(entry.first, guid.toStdU16String())) {
                // Имя найдено: по нему пиктограмма выбирается в рендерере.
                break;
            }
        }
        if (!guid.isEmpty()) {
            std::u16string error;
            std::vector<std::uint8_t> payload;
            const std::u16string element =
                v8::metadata::cf::referencePayloadName(guid.toStdU16String());
            if (cfReader_->readElementPayload(element, &payload, &error)) {
                std::u16string text;
                if (cfReader_->readPayloadText(payload, &text, &error)) {
                    std::vector<std::uint8_t> bytes;
                    bool transparent = false;
                    if (v8::metadata::picturePayloadBytes(text, &bytes, &transparent, &error) &&
                        !bytes.empty()) {
                        const QByteArray image =
                            v8::formui::pictureImageBytes(bytes);
                        pixmap.loadFromData(image);
                    }
                }
            }
        }
    }
    formPictureCache_.insert(token, pixmap);
    return pixmap;
}

void MainWindow::showMessagesDock() {
    if (outputDock_ == nullptr) {
        return;
    }
    outputDock_->show();
    outputDock_->raise();
    if (outputDockAction_ != nullptr) {
        const QSignalBlocker blocker(outputDockAction_);
        outputDockAction_->setChecked(true);
    }
}

void MainWindow::showMetadataInspector(const QString& title) {
    if (objectInspectorStack_ == nullptr || propertiesStack_ == nullptr) {
        return;
    }
    objectInspectorStack_->setCurrentWidget(propertiesStack_);
    if (objectInspectorDock_ == nullptr) {
        return;
    }
    objectInspectorDock_->setWindowTitle(title.isEmpty() ? QStringLiteral("Свойства объекта")
                                                       : QStringLiteral("Свойства: ") + title);
    objectInspectorDock_->show();
    objectInspectorDock_->raise();
    if (inspectorDockAction_ != nullptr && !inspectorDockAction_->isChecked()) {
        const QSignalBlocker blocker(inspectorDockAction_);
        inspectorDockAction_->setChecked(true);
    }
}

void MainWindow::saveUiState() {
    // Снимки и smoke-прогоны не трогают раскладку пользователя.
    if (qEnvironmentVariableIsSet("V8DESIGNER_NO_UI_RESTORE")) {
        return;
    }
    QSettings settings(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                       QStringLiteral("v8designer"));
    settings.setValue(QStringLiteral("ui/dockStateVersion"), 1);
    settings.setValue(QStringLiteral("ui/dockState"), saveState(1));
    settings.setValue(QStringLiteral("ui/geometry"), saveGeometry());
    settings.sync();
}

void MainWindow::restoreUiState() {
    // Автоматические прогоны (снимки, smoke) видят стартовую раскладку и
    // размер окна, сохранённые пользователем настройки для них не действуют.
    if (qEnvironmentVariableIsSet("V8DESIGNER_NO_UI_RESTORE")) {
        return;
    }
    QSettings settings(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                       QStringLiteral("v8designer"));
    if (settings.value(QStringLiteral("ui/dockStateVersion"), 0).toInt() != 1) {
        return;
    }
    const QByteArray geometry = settings.value(QStringLiteral("ui/geometry")).toByteArray();
    if (!geometry.isEmpty()) {
        restoreGeometry(geometry);
    }
    const QByteArray state = settings.value(QStringLiteral("ui/dockState")).toByteArray();
    if (state.isEmpty()) {
        return;
    }
    uiStateRestored_ = restoreState(state, 1);
    // Структура формы принадлежит открытому документу: пустой док на старте
    // только отнимает место.  Он появится сам при открытии формы, а позиция
    // (в том числе отстыкованное окно) уже восстановлена выше.
    if (structureDock_ != nullptr) {
        structureDock_->hide();
        if (structureDockAction_ != nullptr) {
            const QSignalBlocker blocker(structureDockAction_);
            structureDockAction_->setChecked(true);
        }
    }
}

void MainWindow::hideInspectorDockTemporarily() {
    if (objectInspectorDock_ == nullptr || !objectInspectorDock_->isVisible()) {
        return;
    }
    objectInspectorDock_->hide();
    // hide() выставляет галочку пункта меню в false через visibilityChanged, а
    // прячем док мы сами: пользователь его не закрывал, и при выборе элемента
    // он должен вернуться без ручного включения (ADR-0167).
    if (inspectorDockAction_ != nullptr) {
        const QSignalBlocker blocker(inspectorDockAction_);
        inspectorDockAction_->setChecked(true);
    }
}

void MainWindow::updateObjectInspectorForCurrentTab() {
    if (objectInspectorDock_ == nullptr || objectInspector_ == nullptr) {
        return;
    }
    // Конструктор формы приносит в правый док свой инспектор: свойства
    // элемента и реквизиты формы ближе к полотну, чем палитра метаданных.
    if (FormDesigner* designer = currentDesigner()) {
        QWidget* page = documentInspectorPages_.value(designer, nullptr);
        if (page != nullptr && objectInspectorStack_ != nullptr) {
            objectInspectorStack_->setCurrentWidget(page);
            objectInspectorDock_->setWindowTitle(QStringLiteral("Свойства формы"));
            if (inspectorDockAction_ == nullptr || inspectorDockAction_->isChecked()) {
                objectInspectorDock_->show();
            }
            objectInspectorDock_->raise();
        }
        return;
    }
    FormView* view = currentFormView();
    if (view == nullptr) {
        // В стеке могла остаться страница конструктора: на вкладке модуля её
        // свойства не должны выглядеть свойствами модуля.
        if (objectInspectorStack_ != nullptr &&
            documentInspectorPages_.values().contains(objectInspectorStack_->currentWidget())) {
            objectInspectorStack_->setCurrentWidget(propertiesStack_);
            objectInspectorDock_->setWindowTitle(QStringLiteral("Инспектор объектов"));
        }
        if (objectInspectorStack_ != nullptr &&
            objectInspectorStack_->currentWidget() == propertiesStack_) {
            return;
        }
        objectInspector_->clearObject();
        objectInspectorDock_->setWindowTitle(QStringLiteral("Инспектор объектов"));
        hideInspectorDockTemporarily();
        return;
    }
    if (objectInspectorStack_ != nullptr) {
        objectInspectorStack_->setCurrentWidget(objectInspector_);
    }
    // Пока в форме ничего не выбрано, правый док отнимал бы треть ширины у
    // макета: показываем его только при выборе элемента (ADR-0167).
    if (view->hasSelectedItem()) {
        if (inspectorDockAction_ == nullptr || inspectorDockAction_->isChecked()) {
            objectInspectorDock_->show();
            objectInspectorDock_->raise();
        }
    } else {
        hideInspectorDockTemporarily();
    }
    view->refreshInspector();
}

void MainWindow::populateEmptyTree() {
    tree_->clear();
    tree_->setUpdatesEnabled(false);

    // Запуск без базы: дерево как у пустой конфигурации в конфигураторе 1С —
    // корень «Конфигурация» и стандартные ветки без объектов.  Набор и порядок
    // веток задаёт тот же каталог CfCatalog, что раскладывает дерево открытой
    // базы (ADR-0013), поэтому пустое дерево не отличается от 1С по составу.
    // Демонстрационных объектов здесь нет: иначе пустая модель неотличима от
    // открытой базы (ADR-0081, ADR-0082).
    auto* root = new QTreeWidgetItem(tree_);
    root->setText(0, QStringLiteral("Конфигурация"));
    root->setIcon(0, MetadataIcons::rootIcon());
    root->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Root));
    root->setToolTip(
        0, QStringLiteral("Конфигурация не открыта\n") + texts::openFileHint() +
               QStringLiteral("\n"
                              "Файл → Создать базу… (Ctrl+N)\n"
                              "Файл → Создать внешнюю обработку… / внешний отчёт…"));
    QFont rootFont = root->font(0);
    rootFont.setBold(true);
    root->setFont(0, rootFont);

    // «Общие» — отдельная группа, как в 1С: внутри неё подсистемы, модули,
    // роли и прочие общие коллекции.  Пустые коллекции в конфигураторе видны
    // всегда, поэтому у них нет объектов, но место в дереве они занимают.
    QTreeWidgetItem* commonItem = addCommonGroupItem(root);
    for (const QString& guid : CfCatalog::commonOrder()) {
        if (CfCatalog::showsEmptyBranch(guid)) {
            addCfPlaceholderItem(commonItem, guid);
        }
    }
    QTreeWidgetItem* documentsItem = nullptr;
    for (const QString& guid : CfCatalog::topLevelOrder()) {
        QTreeWidgetItem* item = addCfPlaceholderItem(root, guid);
        if (CfCatalog::isDocuments(guid)) {
            documentsItem = item;
        }
    }

    // «Нумераторы» и «Последовательности» — подветки «Документов». В 1С они
    // есть и у конфигурации без документов, поэтому без базы дерево повторяет
    // их так же, как дерево открытой конфигурации (ADR-0013, ADR-0082).
    if (documentsItem != nullptr) {
        for (const QString& guid : CfCatalog::documentsChildOrder()) {
            addCfPlaceholderItem(documentsItem, guid);
        }
    }

    // Раскрыт корень, стандартные ветки — свёрнуты, как в конфигураторе 1С
    // при открытии пустой конфигурации. Шеврон получают только ветки с
    // детьми: «Общие» и «Документы».
    root->setExpanded(true);
    tree_->setUpdatesEnabled(true);

    // Корень выделен сразу: инспектор показывает сведения о конфигурации, а
    // не «объект не выбран».
    tree_->setCurrentItem(root);
    updateTreeHint();
}

void MainWindow::openDatabase() {
    const QString path = QFileDialog::getOpenFileName(
        this, texts::openFileDialogTitle(), QString(),
        texts::openFileFilters());
    if (path.isEmpty()) {
        return;
    }
    openPath(path, FailureReport::Dialog);
}

void MainWindow::openExternalObject(bool report) {
    const QString path = QFileDialog::getOpenFileName(
        this, texts::openExternalDialogTitle(report),
        cfPath_.isEmpty() ? QString() : QFileInfo(cfPath_).absolutePath(),
        texts::openExternalFilters());
    if (path.isEmpty()) {
        return;
    }
    openPath(path, FailureReport::Dialog);
}

void MainWindow::openDatabaseFolder() {
    const QString path = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Открыть папку файловой базы 1С"), QString(),
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (path.isEmpty()) {
        return;
    }
    openPath(path, FailureReport::Dialog);
}

void MainWindow::createDatabase() {
    const QString parent = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Создать базу: выберите каталог"), QString(),
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (parent.isEmpty()) {
        return;
    }
    bool accepted = false;
    const QString typed = QInputDialog::getText(
        this, QStringLiteral("Создать базу"), QStringLiteral("Имя папки новой базы:"),
        QLineEdit::Normal, QStringLiteral("Новая база"), &accepted);
    if (!accepted) {
        return;
    }
    const QString name = typed.trimmed();
    if (name.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Создать базу"),
                             QStringLiteral("Имя папки не может быть пустым."));
        return;
    }
    const QString folder = QDir(parent).filePath(name);
    if (QFileInfo::exists(folder)) {
        QMessageBox::warning(
            this, QStringLiteral("Создать базу"),
            QStringLiteral("Папка уже существует:\n%1\n\nВыберите другое имя.").arg(folder));
        return;
    }
    if (!QDir().mkpath(folder)) {
        QMessageBox::critical(
            this, QStringLiteral("Создать базу"),
            QStringLiteral("Не удалось создать папку:\n%1").arg(folder));
        return;
    }
    const QString databasePath = QDir(folder).filePath(QStringLiteral("1Cv8.1CD"));
    std::u16string error;
    if (!v8::storage::createEmptyDatabase(
            std::filesystem::path(databasePath.toStdU16String()), &error)) {
        // Папку создали мы сами и до файла базы дело не дошло: не оставляем её.
        QDir().rmdir(folder);
        QMessageBox::critical(
            this, QStringLiteral("Создать базу"),
            QStringLiteral("Не удалось создать базу:\n%1").arg(toQString(error)));
        return;
    }
    appendOutput(QStringLiteral("Создана пустая база: %1").arg(databasePath));
    statusBar()->showMessage(QStringLiteral("База создана: %1").arg(folder), 5000);
    openPath(databasePath, FailureReport::Dialog);
}

namespace {

QString externalObjectKindTitle(bool report) {
    return report ? QStringLiteral("Внешний отчёт") : QStringLiteral("Внешняя обработка");
}

QString externalObjectSuffix(bool report) {
    return report ? QStringLiteral(".erf") : QStringLiteral(".epf");
}

/// Имя объекта по имени выбранного файла: 1С не допускает пробелы и знаки
/// препинания в имени, поэтому заменяем их подчёркиванием и не начинаем с
/// цифры.  Если от имени файла ничего не осталось, даём имя по умолчанию.
QString externalObjectDefaultName(const QString& path, bool report) {
    const QString base = QFileInfo(path).completeBaseName();
    QString name;
    name.reserve(base.size());
    for (qsizetype i = 0; i < base.size(); ++i) {
        const QChar ch = base.at(i);
        if (ch.isLetter() || ch == QLatin1Char('_') || (i > 0 && ch.isDigit())) {
            name.append(ch);
        } else if (i == 0 && ch.isDigit()) {
            name.append(QLatin1Char('_'));
            name.append(ch);
        } else {
            name.append(QLatin1Char('_'));
        }
    }
    if (name.isEmpty()) {
        name = report ? QStringLiteral("ВнешнийОтчет1") : QStringLiteral("ВнешняяОбработка1");
    }
    if (name.size() > 80) {
        name.truncate(80);
    }
    return name;
}

bool isExternalConfiguration(const v8::metadata::cf::Configuration& configuration) {
    return configuration.kind == v8::metadata::cf::ConfigurationKind::ExternalProcessing ||
           configuration.kind == v8::metadata::cf::ConfigurationKind::ExternalReport;
}

std::u16string externalDefaultFormUuid(const QString& path) {
    if (path.isEmpty()) {
        return {};
    }
    v8::metadata::cf::ExternalObjectInfo info;
    std::u16string error;
    if (!v8::metadata::cf::readExternalObject(
            std::filesystem::path(path.toStdU16String()), &info, &error)) {
        return {};
    }
    return info.defaultFormUuid;
}

} // namespace

bool MainWindow::newExternalObject(bool report) {
    const QString suffix = externalObjectSuffix(report);
    QString directory = cfPath_.isEmpty() ? QDir::currentPath()
                                           : QFileInfo(cfPath_).absolutePath();
    const QString defaultName =
        report ? QStringLiteral("ВнешнийОтчет1") : QStringLiteral("ВнешняяОбработка1");
    const QString path = QFileDialog::getSaveFileName(
        this, report ? QStringLiteral("Создать внешний отчёт")
                     : QStringLiteral("Создать внешнюю обработку"),
        QDir(directory).filePath(defaultName + suffix),
        QStringLiteral("%1 1С (*%2);;Все файлы (*)")
            .arg(externalObjectKindTitle(report), suffix));
    if (path.isEmpty()) {
        return false;
    }

    QString target = path;
    if (!target.endsWith(suffix, Qt::CaseInsensitive)) {
        if (QFileInfo(target).suffix().isEmpty()) {
            target += suffix;
        } else {
            QMessageBox::warning(
                this, QStringLiteral("Неверное расширение"),
                QStringLiteral("Для внешнего объекта нужен файл с расширением %1.").arg(suffix));
            return false;
        }
    }
    if (QFileInfo::exists(target)) {
        QMessageBox::warning(
            this, QStringLiteral("Файл уже существует"),
            QStringLiteral("Файл уже существует:\n%1\n\nСуществующий файл не перезаписывается.")
                .arg(target));
        return false;
    }

    const QString defaultObjectName = externalObjectDefaultName(target, report);
    ExternalObjectDialog dialog(externalObjectKindTitle(report).toLower(), defaultObjectName,
                                defaultObjectName, QString(), this, true);
    dialog.setWindowTitle(report ? QStringLiteral("Новый внешний отчёт")
                                 : QStringLiteral("Новая внешняя обработка"));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    return createExternalObjectFile(target, report, dialog.name(), dialog.synonym(),
                                    dialog.comment(), true);
}

bool MainWindow::createExternalObjectFile(const QString& path, bool report, const QString& name,
                                         const QString& synonym, const QString& comment,
                                         bool interactive) {
    v8::metadata::cf::ExternalObjectInfo created;
    std::u16string failure;
    const v8::metadata::cf::ExternalKind kind =
        report ? v8::metadata::cf::ExternalKind::Report
               : v8::metadata::cf::ExternalKind::DataProcessor;
    if (!v8::metadata::cf::createExternalObject(
            std::filesystem::path(path.toStdU16String()), kind, name.toStdU16String(),
            synonym.toStdU16String(), comment.toStdU16String(), &created, &failure)) {
        const QString message = toQString(failure);
        qWarning("v8designer: внешний объект не создан: %s", qUtf8Printable(message));
        appendOutput(message);
        showMessagesDock();
        statusBar()->showMessage(
            QStringLiteral("Внешний объект не создан: %1").arg(message));
        if (interactive) {
            QMessageBox::warning(this, report ? QStringLiteral("Внешний отчёт не создан")
                                              : QStringLiteral("Внешняя обработка не создана"),
                                 message);
        }
        return false;
    }

    // Файл создан с нуля: его можно сразу открыть, чтобы меню объекта было
    // доступно без отдельного «Открыть файл базы».  openPath перечитывает
    // дерево и очищает «Сообщения», поэтому итог пишем после него.
    if (!openPath(path, interactive ? FailureReport::Dialog : FailureReport::Output)) {
        qWarning("v8designer: файл %s создан, но не открыт", qUtf8Printable(path));
        appendOutput(QStringLiteral("Файл создан, но не открыт: %1").arg(path));
        showMessagesDock();
        return false;
    }
    appendOutput(report ? QStringLiteral("Внешний отчёт создан: %1").arg(path)
                        : QStringLiteral("Внешняя обработка создана: %1").arg(path));
    selectTreeNode(toQString(created.name));
    statusBar()->showMessage(
        report ? QStringLiteral("Внешний отчёт создан: %1").arg(QFileInfo(path).fileName())
               : QStringLiteral("Внешняя обработка создана: %1")
                     .arg(QFileInfo(path).fileName()));
    return true;
}

bool MainWindow::openFile(const QString& path) {
    if (path.endsWith(QStringLiteral(".v8form"), Qt::CaseInsensitive)) {
        return openFormDesignFile(path, FailureReport::Output);
    }
    // Запуск из командной строки: об ошибке сообщаем в панели «Сообщения», а не
    // модальным окном, иначе конфигуратор нельзя запустить из скрипта.
    return openPath(path, FailureReport::Output);
}

bool MainWindow::selectTreeNode(const QString& text) {
    if (tree_ == nullptr || text.isEmpty()) {
        return false;
    }

    // Сначала ищем объект метаданных: имя конфигурации и заголовки коллекций
    // тоже содержат имена, и без этого «Типы» выбрало бы корень «Типы 1С».
    // Точное совпадение важнее вхождения: «Номенклатура» — это справочник, а
    // не общий модуль «НоменклатураВызовСервера».
    const auto find = [this, &text](bool objectsOnly, bool exact) -> QTreeWidgetItem* {
        QTreeWidgetItemIterator it(tree_);
        while (*it != nullptr) {
            QTreeWidgetItem* item = *it;
            ++it;
            if (objectsOnly &&
                item->data(0, NodeKindRole).toInt() != static_cast<int>(TreeNodeKind::Object)) {
                continue;
            }
            const QString label = item->text(0);
            const bool match = exact ? label.compare(text, Qt::CaseInsensitive) == 0
                                     : label.contains(text, Qt::CaseInsensitive);
            if (match) {
                return item;
            }
        }
        return nullptr;
    };

    QTreeWidgetItem* item = find(true, true);
    if (item == nullptr) {
        item = find(true, false);
    }
    if (item == nullptr) {
        item = find(false, true);
    }
    if (item == nullptr) {
        item = find(false, false);
    }
    if (item == nullptr) {
        return false;
    }
    for (QTreeWidgetItem* parent = item->parent(); parent != nullptr; parent = parent->parent()) {
        parent->setExpanded(true);
    }
    tree_->setCurrentItem(item);
    tree_->scrollToItem(item);
    showMetadataInspector();
    return true;
}

bool MainWindow::openPath(const QString& path, FailureReport report) {
    // Несохранённый модуль внешней формы не должен молча пропасть при
    // открытии другого файла: дерево и вкладки прежнего файла закрываются.
    if (!confirmDiscardOpenFormModules()) {
        return false;
    }
    std::u16string error;
    std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(std::filesystem::path(path.toStdU16String()), &error);
    if (reader == nullptr) {
        const QString message = toQString(error);
        if (report == FailureReport::Dialog) {
            QMessageBox::warning(this, QStringLiteral("Не удалось открыть базу"), message);
        } else {
            output_->clear();
            appendOutput(message);
            showMessagesDock();
        }
        statusBar()->showMessage(
            QStringLiteral("Не удалось открыть %1 — %2").arg(QFileInfo(path).fileName(), message));
        return false;
    }

    cfReader_ = std::move(reader);
    cfPath_ = path;
    // Модули прошлой базы не должны остаться открытыми в новой.
    closeModuleTabs();
    rootModules_.clear();
    rootModulesLoaded_ = false;

    const v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    // Таблица стилей нужна форме из .1CD: ссылки на элемент стиля записаны
    // GUID-ом, а имя («ИтогиФон») знает только конфигурация.
    styleNames_ = v8::form::styleNamesFromConfiguration(configuration);
    // Так же и общие картинки: двоичная форма ссылается на них GUID-ом, а
    // пиктограмму на кнопке рендерер выбирает по имени (ADR-0135).
    pictureNames_ = v8::form::pictureNamesFromConfiguration(configuration);
    populateCfTree();
    showCfProperties(nullptr);

    output_->clear();
    for (const std::u16string& warning : configuration.warnings) {
        appendOutput(toQString(warning));
    }

    setWindowTitle(QStringLiteral("v8toolkit — Конфигуратор — %1 · %2")
                       .arg(QFileInfo(path).fileName(), v8::shell::buildTag()));
    refreshUpdateAvailability();
    updateOpenStatus();
    return true;
}

void MainWindow::updateOpenStatus() {
    if (cfReader_ == nullptr || cfPath_.isEmpty()) {
        return;
    }
    const v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    statusBar()->showMessage(
        QStringLiteral("Открыто: %1 — %2, объектов: %3")
            .arg(QFileInfo(cfPath_).fileName(), toQString(configuration.formatLabel))
            .arg(static_cast<qulonglong>(configuration.objectCount())));
}

void MainWindow::populateCfTree() {
    tree_->clear();
    if (cfReader_ == nullptr) {
        updateTreeHint();
        return;
    }
    tree_->setUpdatesEnabled(false);

    const v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    const bool isConfiguration =
        configuration.kind == v8::metadata::cf::ConfigurationKind::Configuration;
    // Внешние обработки и отчёты описывают одну коллекцию: пустых стандартных
    // веток у них не бывает.
    const bool showEmptyBranches =
        isConfiguration || configuration.kind == v8::metadata::cf::ConfigurationKind::Extension;

    // Корень: 1С показывает имя конфигурации без служебных пометок.
    auto* root = new QTreeWidgetItem(tree_);
    const QString displayName = toQString(configuration.displayName());
    root->setText(0, isConfiguration ? displayName
                                     : QStringLiteral("%1 (%2)").arg(
                                           displayName, toQString(configuration.kindTitle)));
    root->setIcon(0, MetadataIcons::rootIcon());
    root->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Root));
    QString rootTip =
        QStringLiteral("%1\nФайл: %2").arg(toQString(configuration.kindTitle), cfPath_);
    if (!configuration.formatLabel.empty()) {
        rootTip += QStringLiteral("\nФормат: ") + toQString(configuration.formatLabel);
    }
    if (!configuration.version.empty()) {
        rootTip += QStringLiteral("\nВерсия: ") + toQString(configuration.version);
    }
    if (!configuration.configGuid.empty()) {
        rootTip += QStringLiteral("\nGUID: ") + toQString(configuration.configGuid);
    }
    rootTip +=
        QStringLiteral("\nОбъектов: %1").arg(static_cast<qulonglong>(configuration.objectCount()));
    root->setToolTip(0, rootTip);
    QFont rootFont = root->font(0);
    rootFont.setBold(true);
    root->setFont(0, rootFont);

    // Порядок коллекций в файле произвольный, поэтому индексируем их по GUID
    // и расставляем ветки так, как это делает конфигуратор 1С.
    QHash<QString, int> categoryByGuid;
    for (int index = 0; index < static_cast<int>(configuration.categories.size()); ++index) {
        const QString guid = toQString(configuration.categories[index].guid).toLower();
        if (!guid.isEmpty() && !categoryByGuid.contains(guid)) {
            categoryByGuid.insert(guid, index);
        }
    }
    QSet<int> shown;

    bool hasCommon = false;
    for (const v8::metadata::cf::Category& category : configuration.categories) {
        if (CfCatalog::isCommon(toQString(category.guid))) {
            hasCommon = true;
            break;
        }
    }

    // «Общие» — первая группа: модули, формы, роли, языки.
    if (showEmptyBranches || hasCommon) {
        QTreeWidgetItem* commonItem = addCommonGroupItem(root);

        // Состав «Общих» задаёт каталог, а не файл: устаревшие «Интерфейсы»
        // стоят там же, где их показывает 1С, — между формами и макетами.
        for (const QString& guid : CfCatalog::commonOrder()) {
            const int index = categoryByGuid.value(guid, -1);
            if (index >= 0) {
                addCfCategoryItem(commonItem, index);
                shown.insert(index);
            } else if (showEmptyBranches && CfCatalog::showsEmptyBranch(guid)) {
                addCfPlaceholderItem(commonItem, guid);
            }
        }
    }

    // Остальные стандартные ветки в порядке 1С.
    QTreeWidgetItem* documentsItem = nullptr;
    for (const QString& guid : CfCatalog::topLevelOrder()) {
        const int index = categoryByGuid.value(guid, -1);
        if (index >= 0) {
            QTreeWidgetItem* categoryItem = addCfCategoryItem(root, index);
            shown.insert(index);
            if (CfCatalog::isDocuments(guid)) {
                documentsItem = categoryItem;
            }
        } else if (showEmptyBranches) {
            QTreeWidgetItem* categoryItem = addCfPlaceholderItem(root, guid);
            if (CfCatalog::isDocuments(guid)) {
                documentsItem = categoryItem;
            }
        }
    }

    // Нумераторы и последовательности — первые подветки «Документов».  Если
    // коллекции в файле нет, 1С всё равно показывает ветку, поэтому пустая
    // конфигурация получает те же заглушки, что и пустое дерево без базы.
    if (documentsItem != nullptr) {
        int insertIndex = 0;
        for (const QString& guid : CfCatalog::documentsChildOrder()) {
            QTreeWidgetItem* subItem = nullptr;
            const int index = categoryByGuid.value(guid, -1);
            if (index >= 0) {
                subItem = addCfCategoryItem(documentsItem, index);
                shown.insert(index);
            } else if (showEmptyBranches) {
                subItem = addCfPlaceholderItem(documentsItem, guid);
            }
            if (subItem == nullptr) {
                continue;
            }
            subItem = documentsItem->takeChild(documentsItem->indexOfChild(subItem));
            documentsItem->insertChild(insertIndex++, subItem);
        }
    }

    // Коллекции, которых нет в каталоге, остаются в конце в порядке файла,
    // чтобы ничего не потерять.
    for (int index = 0; index < static_cast<int>(configuration.categories.size()); ++index) {
        if (!shown.contains(index)) {
            addCfCategoryItem(root, index);
        }
    }

    // По умолчанию дерево выглядит как в 1С: раскрыт только корень.
    root->setExpanded(true);
    tree_->setUpdatesEnabled(true);

    applyTreeFilter(treeFilter_ != nullptr ? treeFilter_->text() : QString());
    updateTreeHint();
    tree_->setCurrentItem(root);
}

QTreeWidgetItem* MainWindow::addCommonGroupItem(QTreeWidgetItem* root) {
    auto* commonItem = new QTreeWidgetItem(root);
    commonItem->setText(0, QStringLiteral("Общие"));
    commonItem->setIcon(0, MetadataIcons::groupIcon());
    commonItem->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Group));
    commonItem->setToolTip(0, QStringLiteral("Общие объекты конфигурации"));
    QFont commonFont = commonItem->font(0);
    commonFont.setBold(true);
    commonItem->setFont(0, commonFont);
    return commonItem;
}

QTreeWidgetItem* MainWindow::addCfCategoryItem(QTreeWidgetItem* parent, int categoryIndex) {
    const v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    const v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    const QString title = toQString(category.title);
    const QString typeTitle = toQString(category.typeTitle);
    const QString guid = toQString(category.guid);

    auto* item = new QTreeWidgetItem(parent);
    item->setText(0, title);
    item->setIcon(0, MetadataIcons::icon(cfCategoryIconName(typeTitle)));
    item->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Category));
    item->setData(0, CategoryIndexRole, categoryIndex);
    item->setData(0, ItemGuidRole, guid);
    item->setToolTip(0, QStringLiteral("%1\nТип объекта: %2\nGUID: %3\nОбъектов: %4")
                            .arg(title, typeTitle, guid)
                            .arg(static_cast<qulonglong>(category.objects.size())));
    QFont font = item->font(0);
    font.setBold(true);
    item->setFont(0, font);

    for (int objectIndex = 0; objectIndex < static_cast<int>(category.objects.size());
         ++objectIndex) {
        addCfObjectItem(item, categoryIndex, objectIndex);
    }
    return item;
}

QTreeWidgetItem* MainWindow::addCfPlaceholderItem(QTreeWidgetItem* parent, const QString& guid) {
    const CfCatalog::CategoryInfo* info = CfCatalog::category(guid);
    const QString title = info != nullptr ? info->title : guid;
    const QString typeTitle = info != nullptr ? info->typeTitle : QString();

    auto* item = new QTreeWidgetItem(parent);
    item->setText(0, title);
    item->setIcon(0, MetadataIcons::icon(cfCategoryIconName(typeTitle)));
    item->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Category));
    item->setData(0, ItemGuidRole, guid);
    item->setToolTip(
        0,
        QStringLiteral("%1\nТип объекта: %2\nGUID: %3\nОбъектов: 0").arg(title, typeTitle, guid));
    QFont font = item->font(0);
    font.setBold(true);
    item->setFont(0, font);
    return item;
}

QTreeWidgetItem* MainWindow::addCfObjectItem(QTreeWidgetItem* parent, int categoryIndex,
                                             int objectIndex) {
    const v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    const v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    const v8::metadata::cf::Object& object = category.objects[objectIndex];

    auto* item = new QTreeWidgetItem(parent);
    item->setText(0, toQString(object.displayName()));
    item->setIcon(0, MetadataIcons::icon(cfCategoryIconName(toQString(category.typeTitle))));
    item->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Object));
    item->setData(0, CategoryIndexRole, categoryIndex);
    item->setData(0, ObjectIndexRole, objectIndex);
    item->setData(0, ItemGuidRole, toQString(object.guid));
    item->setData(0, SectionsLoadedRole, false);

    QString tip = QStringLiteral("%1: %2\nGUID: %3")
                      .arg(toQString(object.typeTitle), toQString(object.displayName()),
                           toQString(object.guid));
    if (!object.typeText.empty()) {
        tip += QStringLiteral("\nТип: ") + toQString(object.typeText);
    }
    if (!object.synonym.empty() && object.synonym != object.name) {
        tip += QStringLiteral("\nСиноним: ") + toQString(object.synonym);
    }
    if (!object.comment.empty()) {
        tip += QStringLiteral("\nКомментарий: ") + toQString(object.comment);
    }
    if (!object.elementFound) {
        tip += QStringLiteral("\nЭлемент контейнера не найден");
    }
    // Общий модуль — лист дерева: состава у него нет, а текст открывается
    // двойным кликом.  Заглушка «…» иначе показывала бы на каждом общем модуле
    // «(состав не найден)» и предлагала раскрыть то, чего не существует.
    const bool opensModule = v8::metadata::cf::defaultObjectModuleIndex(category.guid) >= 0;
    if (opensModule) {
        tip += QStringLiteral("\nДвойной клик открывает модуль");
    }
    item->setToolTip(0, tip);

    if (object.elementFound && !opensModule) {
        // Заглушка даёт узлу раскрыватель; состав читается при раскрытии
        // и заменяет её (см. loadCfSections).
        auto* placeholder = new QTreeWidgetItem(item);
        placeholder->setText(0, QStringLiteral("…"));
        placeholder->setFlags(placeholder->flags() & ~Qt::ItemIsSelectable);
    }
    return item;
}

void MainWindow::loadCfSections(QTreeWidgetItem* item) {
    if (cfReader_ == nullptr || item == nullptr) {
        return;
    }
    if (item->data(0, SectionsLoadedRole).toBool()) {
        return;
    }

    const QVariant categoryData = item->data(0, CategoryIndexRole);
    const QVariant objectData = item->data(0, ObjectIndexRole);
    if (!categoryData.isValid() || !objectData.isValid()) {
        return;
    }

    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    const int categoryIndex = categoryData.toInt();
    const int objectIndex = objectData.toInt();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    item->setData(0, SectionsLoadedRole, true);

    // Заглушка «…» больше не нужна: её место занимает состав объекта.
    while (item->childCount() > 0) {
        delete item->takeChild(0);
    }

    if (!cfReader_->loadSections(object)) {
        auto* failed = new QTreeWidgetItem(item);
        failed->setText(0, QStringLiteral("Не удалось прочитать состав"));
        failed->setFlags(failed->flags() & ~Qt::ItemIsSelectable);
        return;
    }

    // Разделы добавляем свёрнутыми, как в Конфигураторе 1С.  Раскрывать их
    // прямо в обработчике itemExpanded нельзя: вложенные раскрытия ломают
    // согласованность строк QTreeModel, и Debug-сборка падает с assert
    // «QList::at: index out of range» в qtbase при двойном клике в дереве.
    for (int sectionIndex = 0; sectionIndex < static_cast<int>(object.sections.size());
         ++sectionIndex) {
        v8::metadata::cf::Section& section = object.sections[sectionIndex];
        // Пустой раздел показывается только у «Макетов»: у справочника и
        // документа макетов может не быть вовсе, а создать первый нужно из
        // дерева — иначе «Добавить макет…» негде нажать (P6, ADR-0172).
        const bool firstTemplate = section.isEmpty() &&
                                   section.kind == v8::metadata::cf::SectionKind::Templates &&
                                   v8::metadata::isTemplateOwnerKind(object.typeTitle);
        if (section.isEmpty() && !firstTemplate) {
            continue;
        }

        auto* sectionItem = new QTreeWidgetItem(item);
        sectionItem->setText(0, QStringLiteral("%1 (%2)")
                                    .arg(toQString(section.title))
                                    .arg(static_cast<int>(section.entries.size())));
        sectionItem->setIcon(0, MetadataIcons::icon(cfSectionIconName(section.kind)));
        sectionItem->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Section));
        sectionItem->setData(0, CategoryIndexRole, categoryIndex);
        sectionItem->setData(0, ObjectIndexRole, objectIndex);
        sectionItem->setData(0, SectionIndexRole, sectionIndex);
        sectionItem->setToolTip(0, QStringLiteral("%1\nGUID раздела: %2")
                                       .arg(toQString(section.title), toQString(section.guid)));
        QFont sectionFont = sectionItem->font(0);
        sectionFont.setBold(true);
        sectionItem->setFont(0, sectionFont);

        const std::u16string defaultFormUuid =
            section.kind == v8::metadata::cf::SectionKind::Forms &&
                    isExternalConfiguration(configuration)
                ? externalDefaultFormUuid(cfPath_)
                : std::u16string();
        for (int entryIndex = 0; entryIndex < static_cast<int>(section.entries.size());
             ++entryIndex) {
            const v8::metadata::cf::Entry& entry = section.entries[entryIndex];
            auto* entryItem = new QTreeWidgetItem(sectionItem);
            const bool defaultForm =
                !defaultFormUuid.empty() &&
                v8::base::equalsIgnoreCase(entry.guid, defaultFormUuid);
            entryItem->setText(0, externalFormTreeLabel(toQString(entry.displayName()),
                                                        defaultForm));
            entryItem->setIcon(0, MetadataIcons::icon(cfSectionIconName(section.kind)));
            entryItem->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Attribute));
            entryItem->setData(0, CategoryIndexRole, categoryIndex);
            entryItem->setData(0, ObjectIndexRole, objectIndex);
            entryItem->setData(0, SectionIndexRole, sectionIndex);
            entryItem->setData(0, EntryIndexRole, entryIndex);

            QString entryTip = QStringLiteral("%1: %2").arg(toQString(entry.typeTitle),
                                                            toQString(entry.displayName()));
            if (!entry.typeText.empty()) {
                entryTip += QStringLiteral("\nТип: ") + toQString(entry.typeText);
            }
            if (!entry.guid.empty()) {
                entryTip += QStringLiteral("\nGUID: ") + toQString(entry.guid);
            }
            if (!entry.synonym.empty()) {
                entryTip += QStringLiteral("\nСиноним: ") + toQString(entry.synonym);
            }
            if (!entry.comment.empty()) {
                entryTip += QStringLiteral("\nКомментарий: ") + toQString(entry.comment);
            }
            if (defaultForm) {
                entryTip += QStringLiteral("\nОсновная форма");
            }
            if (section.kind == v8::metadata::cf::SectionKind::Forms) {
                entryTip += QStringLiteral("\nДвойной клик — открыть форму");
            } else if (section.kind == v8::metadata::cf::SectionKind::Templates) {
                entryTip += QStringLiteral("\nДвойной клик — открыть макет");
            }
            entryItem->setToolTip(0, entryTip);

            for (int childIndex = 0; childIndex < static_cast<int>(entry.children.size());
                 ++childIndex) {
                const v8::metadata::cf::Entry& child = entry.children[childIndex];
                auto* childItem = new QTreeWidgetItem(entryItem);
                childItem->setText(0, toQString(child.displayName()));
                childItem->setIcon(0, MetadataIcons::icon(QStringLiteral("column")));
                childItem->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Attribute));
                childItem->setData(0, CategoryIndexRole, categoryIndex);
                childItem->setData(0, ObjectIndexRole, objectIndex);
                childItem->setData(0, SectionIndexRole, sectionIndex);
                childItem->setData(0, EntryIndexRole, entryIndex);
                childItem->setData(0, ChildEntryIndexRole, childIndex);
                QString childTip = QStringLiteral("%1: %2").arg(toQString(child.typeTitle),
                                                                toQString(child.displayName()));
                if (!child.typeText.empty()) {
                    childTip += QStringLiteral("\nТип: ") + toQString(child.typeText);
                }
                if (!child.guid.empty()) {
                    childTip += QStringLiteral("\nGUID: ") + toQString(child.guid);
                }
                childItem->setToolTip(0, childTip);
            }
        }
    }

    if (item->childCount() == 0) {
        auto* empty = new QTreeWidgetItem(item);
        empty->setText(0, QStringLiteral("(состав не найден)"));
        empty->setFlags(empty->flags() & ~Qt::ItemIsSelectable);
        empty->setForeground(0, palette().mid());
    } else {
        item->setExpanded(true);
    }

    // Раскрытие могло случиться при активном фильтре: применяем его к составу.
    if (treeFilter_ != nullptr && !treeFilter_->text().trimmed().isEmpty()) {
        applyTreeFilter(treeFilter_->text());
    }
}

void MainWindow::applyTreeFilter(const QString& text) {
    if (tree_ == nullptr) {
        return;
    }
    const QString needle = text.trimmed();
    for (int index = 0; index < tree_->topLevelItemCount(); ++index) {
        filterTreeItem(tree_->topLevelItem(index), needle);
    }
}

bool MainWindow::filterTreeItem(QTreeWidgetItem* item, const QString& needle) {
    const int kind = item->data(0, NodeKindRole).toInt();

    if (needle.isEmpty()) {
        item->setHidden(false);
        for (int index = 0; index < item->childCount(); ++index) {
            filterTreeItem(item->child(index), needle);
        }
        return true;
    }

    bool selfMatch = false;
    if (kind == static_cast<int>(TreeNodeKind::Root) ||
        kind == static_cast<int>(TreeNodeKind::Group) ||
        kind == static_cast<int>(TreeNodeKind::Category) ||
        kind == static_cast<int>(TreeNodeKind::Object) ||
        kind == static_cast<int>(TreeNodeKind::Section) ||
        kind == static_cast<int>(TreeNodeKind::Attribute)) {
        selfMatch = item->text(0).contains(needle, Qt::CaseInsensitive) ||
                    item->data(0, ItemGuidRole).toString().contains(needle, Qt::CaseInsensitive);
    }

    bool childMatch = false;
    for (int index = 0; index < item->childCount(); ++index) {
        if (filterTreeItem(item->child(index), needle)) {
            childMatch = true;
        }
    }

    const bool visible = selfMatch || childMatch;
    item->setHidden(!visible);

    // Раскрываем только то, у чего уже есть дети: у нераскрытых объектов
    // состав ещё не прочитан, и фильтр по нему всё равно ничего не найдёт.
    if (visible && (childMatch || kind == static_cast<int>(TreeNodeKind::Category) ||
                    kind == static_cast<int>(TreeNodeKind::Group))) {
        item->setExpanded(true);
    }
    return visible;
}

void MainWindow::updateTreeHint() {
    if (treeHint_ == nullptr) {
        return;
    }

    if (cfReader_ == nullptr) {
        treeHint_->setText(QStringLiteral("Конфигурация не открыта\n") +
                           texts::openFileHint());
        return;
    }

    const v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    int categoryCount = 0;
    for (const v8::metadata::cf::Category& category : configuration.categories) {
        if (!category.isEmpty()) {
            ++categoryCount;
        }
    }

    QString text = QStringLiteral("%1\nОбъектов: %2 · категорий: %3")
                       .arg(toQString(configuration.displayName()))
                       .arg(static_cast<qulonglong>(configuration.objectCount()))
                       .arg(categoryCount);
    if (!configuration.warnings.empty()) {
        text += QStringLiteral("\nПредупреждений: %1")
                    .arg(static_cast<qulonglong>(configuration.warnings.size()));
    }
    treeHint_->setText(text);
}

void MainWindow::runModule() {
    const std::u16string source = currentModuleEditor()->toPlainText().toStdU16String();
    output_->clear();
    showMessagesDock();

    v8::base::DiagnosticSink diagnostics;
    const std::unique_ptr<v8::bsl::Module> module = v8::bsl::parseModule(source, diagnostics);
    if (module == nullptr) {
        for (const v8::base::Diagnostic& diagnostic : diagnostics.diagnostics()) {
            appendOutput(toQString(v8::base::formatDiagnostic(diagnostic)));
        }
        statusBar()->showMessage(QStringLiteral("Ошибка синтаксиса"));
        return;
    }

    v8::bsl::Interpreter interpreter;
    interpreter.setOutput(
        [this](const std::u16string& message) { appendOutput(toQString(message)); });

    const v8::bsl::RunResult result = interpreter.run(*module);
    if (!result.success) {
        appendOutput(QStringLiteral("Ошибка: ") + toQString(result.error));
        statusBar()->showMessage(QStringLiteral("Ошибка выполнения"));
        return;
    }
    appendOutput(QStringLiteral("— Модуль выполнен без ошибок —"));
    statusBar()->showMessage(QStringLiteral("Готово"));
}

void MainWindow::checkModule() {
    const std::u16string source = currentModuleEditor()->toPlainText().toStdU16String();
    showMessagesDock();
    output_->clear();

    v8::base::DiagnosticSink diagnostics;
    const std::unique_ptr<v8::bsl::Module> module = v8::bsl::parseModule(source, diagnostics);
    if (module == nullptr) {
        for (const v8::base::Diagnostic& diagnostic : diagnostics.diagnostics()) {
            appendOutput(toQString(v8::base::formatDiagnostic(diagnostic)));
        }
        statusBar()->showMessage(QStringLiteral("Найдены ошибки"));
        return;
    }
    appendOutput(QStringLiteral("Синтаксис корректен."));
    statusBar()->showMessage(QStringLiteral("Проверка завершена"));
}

void MainWindow::showEmptyConfigurationProperties() {
    propertiesStack_->setCurrentWidget(properties_);
    showMetadataInspector();
    properties_->setRowCount(0);

    const auto addRow = [this](const QString& name, const QString& value) {
        const int row = properties_->rowCount();
        properties_->insertRow(row);
        properties_->setItem(row, 0, new QTableWidgetItem(name));
        properties_->setItem(row, 1, new QTableWidgetItem(value));
    };

    // Показываем ровно то, что известно без базы: имя конфигурации по
    // умолчанию и способ её открыть.  Никаких выдуманных объектов (ADR-0081).
    addRow(QStringLiteral("Имя"), QStringLiteral("Конфигурация"));
    addRow(QStringLiteral("База данных"), QStringLiteral("не открыта"));
    addRow(QStringLiteral("Объектов"), QStringLiteral("0"));
    addRow(QStringLiteral("Открыть"), texts::openFileHint());
    addRow(QStringLiteral("Создать"), QStringLiteral("Файл → Создать базу… (Ctrl+N)"));
    addRow(QStringLiteral("Внешняя обработка"),
           QStringLiteral("Файл → Создать внешнюю обработку…"));
    addRow(QStringLiteral("Внешний отчёт"), QStringLiteral("Файл → Создать внешний отчёт…"));
}

void MainWindow::showEmptyTreeProperties(QTreeWidgetItem* item) {
    const int kind = item == nullptr ? static_cast<int>(TreeNodeKind::Root)
                                     : item->data(0, NodeKindRole).toInt();
    if (kind == static_cast<int>(TreeNodeKind::Root)) {
        showEmptyConfigurationProperties();
        return;
    }

    propertiesStack_->setCurrentWidget(properties_);
    properties_->setRowCount(0);

    const auto addRow = [this](const QString& name, const QString& value) {
        const int row = properties_->rowCount();
        properties_->insertRow(row);
        properties_->setItem(row, 0, new QTableWidgetItem(name));
        properties_->setItem(row, 1, new QTableWidgetItem(value));
    };

    // Группа «Общие»: без базы известен только состав каталога — сколько
    // коллекций 1С показывает в этой ветке.
    if (kind == static_cast<int>(TreeNodeKind::Group)) {
        showMetadataInspector(QStringLiteral("Общие"));
        addRow(QStringLiteral("Группа"), QStringLiteral("Общие"));
        addRow(QStringLiteral("Коллекций"), QString::number(item->childCount()));
        addRow(QStringLiteral("Объектов"), QStringLiteral("0"));
        addRow(QStringLiteral("База данных"), QStringLiteral("не открыта"));
        return;
    }

    // Стандартная ветка без объектов: вид коллекции и её GUID берутся из
    // каталога, объектов нет — база не открыта.
    const CfCatalog::CategoryInfo* info =
        CfCatalog::category(item->data(0, ItemGuidRole).toString());
    if (info == nullptr) {
        showEmptyConfigurationProperties();
        return;
    }
    showMetadataInspector(info->title);
    addRow(QStringLiteral("Коллекция"), info->title);
    addRow(QStringLiteral("Вид объектов"), info->typeTitle);
    addRow(QStringLiteral("Объектов"), QStringLiteral("0"));
    addRow(QStringLiteral("GUID коллекции"), info->guid);
    addRow(QStringLiteral("База данных"), QStringLiteral("не открыта"));
}

void MainWindow::showCfProperties(QTreeWidgetItem* item) {
    properties_->setRowCount(0);
    propertiesStack_->setCurrentWidget(properties_);
    showMetadataInspector();
    if (cfReader_ == nullptr) {
        objectPalette_->clear();
        return;
    }

    const auto addRow = [this](const QString& name, const QString& value) {
        const int row = properties_->rowCount();
        properties_->insertRow(row);
        properties_->setItem(row, 0, new QTableWidgetItem(name));
        properties_->setItem(row, 1, new QTableWidgetItem(value));
    };

    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    int categoryCount = 0;
    for (const v8::metadata::cf::Category& category : configuration.categories) {
        if (!category.isEmpty()) {
            ++categoryCount;
        }
    }

    const auto addConfigurationRows = [&] {
        addRow(QStringLiteral("Файл"), cfPath_);
        addRow(QStringLiteral("Вид"), toQString(configuration.kindTitle));
        addRow(QStringLiteral("Формат"), toQString(configuration.formatLabel));
        addRow(QStringLiteral("Имя"), toQString(configuration.displayName()));
        if (!configuration.synonym.empty()) {
            addRow(QStringLiteral("Синоним"), toQString(configuration.synonym));
        }
        if (!configuration.version.empty()) {
            addRow(QStringLiteral("Версия"), toQString(configuration.version));
        }
        addRow(QStringLiteral("GUID"), toQString(configuration.configGuid));
        addRow(QStringLiteral("Объектов"),
               QString::number(static_cast<qulonglong>(configuration.objectCount())));
        addRow(QStringLiteral("Категорий"), QString::number(categoryCount));
        QStringList rootModuleTitles;
        for (const v8::metadata::cf::RootModule& module : rootModules()) {
            if (module.present) {
                rootModuleTitles << toQString(module.title);
            }
        }
        addRow(QStringLiteral("Корневые модули"),
               rootModuleTitles.isEmpty() ? QStringLiteral("—")
                                          : rootModuleTitles.join(QStringLiteral(", ")));
        addRow(QStringLiteral("Размер"),
               QLocale().formattedDataSize(static_cast<qint64>(configuration.fileSize)));
    };

    const int kind = item == nullptr ? static_cast<int>(TreeNodeKind::Root)
                                     : item->data(0, NodeKindRole).toInt();
    if (kind == static_cast<int>(TreeNodeKind::Root)) {
        addConfigurationRows();
        return;
    }

    if (kind == static_cast<int>(TreeNodeKind::Group)) {
        int collections = 0;
        qulonglong objects = 0;
        for (const v8::metadata::cf::Category& category : configuration.categories) {
            if (!CfCatalog::isCommon(toQString(category.guid))) {
                continue;
            }
            ++collections;
            objects += static_cast<qulonglong>(category.objects.size());
        }
        addRow(QStringLiteral("Группа"), QStringLiteral("Общие"));
        addRow(QStringLiteral("Коллекций"), QString::number(collections));
        addRow(QStringLiteral("Объектов"), QString::number(objects));
        return;
    }

    const QVariant categoryData = item->data(0, CategoryIndexRole);
    if (!categoryData.isValid()) {
        // Заглушка пустой стандартной ветки: объектов в файле нет, но 1С
        // показывает коллекцию всё равно.
        const CfCatalog::CategoryInfo* info =
            CfCatalog::category(item->data(0, ItemGuidRole).toString());
        if (info == nullptr) {
            addConfigurationRows();
            return;
        }
        addRow(QStringLiteral("Коллекция"), info->title);
        addRow(QStringLiteral("Вид объектов"), info->typeTitle);
        addRow(QStringLiteral("Объектов"), QStringLiteral("0"));
        addRow(QStringLiteral("GUID коллекции"), info->guid);
        addRow(QStringLiteral("В конфигурации"), QStringLiteral("коллекция пуста или отсутствует"));
        return;
    }

    const int categoryIndex = categoryData.toInt();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        addConfigurationRows();
        return;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];

    if (kind == static_cast<int>(TreeNodeKind::Category)) {
        addRow(QStringLiteral("Коллекция"), toQString(category.title));
        addRow(QStringLiteral("Вид объектов"), toQString(category.typeTitle));
        addRow(QStringLiteral("Объектов"),
               QString::number(static_cast<qulonglong>(category.objects.size())));
        addRow(QStringLiteral("GUID коллекции"), toQString(category.guid));
        return;
    }

    const QVariant objectData = item->data(0, ObjectIndexRole);
    if (!objectData.isValid()) {
        addConfigurationRows();
        return;
    }
    const int objectIndex = objectData.toInt();
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        addConfigurationRows();
        return;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];

    if (kind == static_cast<int>(TreeNodeKind::Object)) {
        // Объект метаданных показывает палитру свойств, как конфигуратор 1С:
        // разделы слева, значения справа.  Пока только просмотр (ADR-0018).
        // Вкладка «Свойства» активируется сама: выбранный объект — это и есть
        // то, что пользователь ожидает увидеть.
        objectPalette_->setView(v8::metadata::cf::buildObjectView(*cfReader_, object));
        propertiesStack_->setCurrentWidget(objectPalette_);
        showMetadataInspector(toQString(object.displayName()));
        return;
    }

    const QVariant sectionData = item->data(0, SectionIndexRole);
    if (!sectionData.isValid()) {
        addConfigurationRows();
        return;
    }
    const int sectionIndex = sectionData.toInt();
    if (sectionIndex < 0 || sectionIndex >= static_cast<int>(object.sections.size())) {
        addConfigurationRows();
        return;
    }
    const v8::metadata::cf::Section& section = object.sections[sectionIndex];

    if (kind == static_cast<int>(TreeNodeKind::Section)) {
        addRow(QStringLiteral("Раздел"), toQString(section.title));
        addRow(QStringLiteral("Объект"), toQString(object.displayName()));
        addRow(QStringLiteral("Элементов"),
               QString::number(static_cast<qulonglong>(section.entries.size())));
        return;
    }

    const QVariant entryData = item->data(0, EntryIndexRole);
    if (!entryData.isValid()) {
        return;
    }
    const int entryIndex = entryData.toInt();
    if (entryIndex < 0 || entryIndex >= static_cast<int>(section.entries.size())) {
        return;
    }
    const v8::metadata::cf::Entry* entry = &section.entries[entryIndex];
    const QVariant childData = item->data(0, ChildEntryIndexRole);
    if (childData.isValid()) {
        const int childIndex = childData.toInt();
        if (childIndex >= 0 && childIndex < static_cast<int>(entry->children.size())) {
            entry = &entry->children[childIndex];
        }
    }

    addRow(QStringLiteral("Название"), toQString(entry->displayName()));
    if (!entry->synonym.empty()) {
        addRow(QStringLiteral("Синоним"), toQString(entry->synonym));
    }
    if (!entry->comment.empty()) {
        addRow(QStringLiteral("Комментарий"), toQString(entry->comment));
    }
    if (!entry->typeTitle.empty()) {
        addRow(QStringLiteral("Вид элемента"), toQString(entry->typeTitle));
    }
    if (!entry->typeText.empty()) {
        addRow(QStringLiteral("Тип значения"), toQString(entry->typeText));
    }
    if (entry->fillChecking >= 0) {
        addRow(QStringLiteral("Проверка заполнения"), fillCheckingText(entry->fillChecking));
    }
    addRow(QStringLiteral("Раздел"), toQString(section.title));
    addRow(QStringLiteral("Объект"), toQString(object.displayName()));
    addRow(QStringLiteral("GUID"), toQString(entry->guid));
}

const std::vector<v8::metadata::cf::RootModule>& MainWindow::rootModules() {
    if (!rootModulesLoaded_) {
        rootModules_ = cfReader_ != nullptr ? cfReader_->rootModules()
                                            : std::vector<v8::metadata::cf::RootModule>();
        rootModulesLoaded_ = true;
    }
    return rootModules_;
}

QPlainTextEdit* MainWindow::currentModuleEditor() const {
    QWidget* current = tabs_->currentWidget();
    if (QPlainTextEdit* editor = moduleTabEditors_.value(current)) {
        return editor;
    }
    if (current == moduleTab_) {
        return editor_;
    }
    if (QPlainTextEdit* editor = moduleTabEditors_.value(lastModuleTab_)) {
        return editor;
    }
    return editor_;
}

void MainWindow::closeModuleTabs() {
    const QList<QWidget*> tabs = moduleTabs_.values();
    for (QWidget* tab : tabs) {
        const int index = tabs_->indexOf(tab);
        if (index >= 0) {
            tabs_->removeTab(index);
        }
        moduleTabEditors_.remove(tab);
        moduleBindings_.remove(tab);
        moduleDirty_.remove(tab);
        tab->deleteLater();
    }
    moduleTabs_.clear();

    // Вкладки форм и макетов принадлежат прежней базе: их содержимое больше
    // не соответствует открытому файлу.
    const QList<QWidget*> content = contentTabs_.values();
    for (QWidget* tab : content) {
        const int index = tabs_->indexOf(tab);
        if (index >= 0) {
            tabs_->removeTab(index);
        }
        detachDocumentPanels(tab);
        tab->deleteLater();
    }
    contentTabs_.clear();
    updateDocumentPanels();

    lastModuleTab_ = nullptr;
    if (moduleTab_ != nullptr) {
        tabs_->setCurrentWidget(moduleTab_);
    }
}

void MainWindow::showTreeContextMenu(const QPoint& position) {
    if (cfReader_ == nullptr || tree_ == nullptr) {
        return;
    }
    // Клавиатурный вызов (Shift+F10, клавиша «Меню») приходит без координат —
    // тогда меню относится к текущему узлу, как в конфигураторе 1С.
    QTreeWidgetItem* item = tree_->itemAt(position);
    const bool fromKeyboard = item == nullptr;
    if (fromKeyboard) {
        item = tree_->currentItem();
    }
    if (item == nullptr) {
        return;
    }
    const int kind = item->data(0, NodeKindRole).toInt();
    const QPoint anchor = fromKeyboard ? tree_->visualItemRect(item).center() : position;

    if (kind == static_cast<int>(TreeNodeKind::Root)) {
        // У внешних обработок и отчётов корневых модулей не бывает: без них
        // контекстное меню не нужно.
        const std::vector<v8::metadata::cf::RootModule>& modules = rootModules();

        QMenu menu(this);
        for (int index = 0; index < static_cast<int>(modules.size()); ++index) {
            const v8::metadata::cf::RootModule& module = modules[index];
            QAction* action = menu.addAction(
                module.present ? openModuleLabel(module.title)
                               : QStringLiteral("Создать: %1").arg(toQString(module.title)));
            if (!module.present) {
                action->setToolTip(QStringLiteral("Модуль будет создан при первом сохранении"));
            }
            connect(action, &QAction::triggered, this, [this, index] { openRootModule(index); });
        }
        menu.exec(tree_->viewport()->mapToGlobal(anchor));
        return;
    }

    // Состав внешнего объекта: реквизиты и табличные части (с колонками).
    // Ветки ниже разбирают такие узлы как справочные, поэтому внешний узел
    // нужно отличить до них.
    if (kind == static_cast<int>(TreeNodeKind::Attribute) && cfReader_ != nullptr) {
        const QVariant categoryData = item->data(0, CategoryIndexRole);
        const QVariant objectData = item->data(0, ObjectIndexRole);
        const QVariant sectionData = item->data(0, SectionIndexRole);
        const QVariant entryData = item->data(0, EntryIndexRole);
        if (categoryData.isValid() && objectData.isValid() && sectionData.isValid() &&
            entryData.isValid()) {
            v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
            const int categoryIndex = categoryData.toInt();
            const int objectIndex = objectData.toInt();
            if (isExternalConfiguration(configuration) && categoryIndex >= 0 &&
                categoryIndex < static_cast<int>(configuration.categories.size()) &&
                objectIndex >= 0 &&
                objectIndex < static_cast<int>(
                                  configuration.categories[categoryIndex].objects.size())) {
                v8::metadata::cf::Object& object =
                    configuration.categories[categoryIndex].objects[objectIndex];
                const int sectionIndex = sectionData.toInt();
                if (sectionIndex >= 0 &&
                    sectionIndex < static_cast<int>(object.sections.size()) &&
                    (object.sections[sectionIndex].kind ==
                         v8::metadata::cf::SectionKind::TabularSections ||
                     object.sections[sectionIndex].kind ==
                         v8::metadata::cf::SectionKind::Attributes)) {
                    const int entryIndex = entryData.toInt();
                    if (entryIndex < 0 ||
                        entryIndex >= static_cast<int>(
                                         object.sections[sectionIndex].entries.size())) {
                        return;
                    }
                    const bool tabular = object.sections[sectionIndex].kind ==
                                         v8::metadata::cf::SectionKind::TabularSections;
                    const QVariant childData = item->data(0, ChildEntryIndexRole);
                    if (!tabular) {
                        QMenu menu(this);
                        QAction* properties = menu.addAction(
                            QStringLiteral("Свойства реквизита…"));
                        connect(properties, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, entryIndex] {
                                    editExternalAttribute(categoryIndex, objectIndex,
                                                          entryIndex, true);
                                });
                        QAction* remove = menu.addAction(
                            QStringLiteral("Удалить реквизит…"));
                        connect(remove, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, entryIndex] {
                                    removeExternalAttribute(categoryIndex, objectIndex,
                                                            entryIndex, true);
                                });
                        menu.exec(tree_->viewport()->mapToGlobal(anchor));
                        return;
                    }
                    QMenu menu(this);
                    if (childData.isValid()) {
                        QAction* properties = menu.addAction(
                            QStringLiteral("Свойства реквизита ТЧ…"));
                        connect(properties, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, entryIndex, childData] {
                                    editExternalTabularAttribute(
                                        categoryIndex, objectIndex, entryIndex,
                                        childData.toInt(), true);
                                });
                        QAction* remove = menu.addAction(
                            QStringLiteral("Удалить реквизит ТЧ…"));
                        connect(remove, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, entryIndex, childData] {
                                    removeExternalTabularAttribute(
                                        categoryIndex, objectIndex, entryIndex,
                                        childData.toInt(), true);
                                });
                    } else {
                        QAction* onForm = menu.addAction(
                            QStringLiteral("Добавить на форму…"));
                        onForm->setToolTip(QStringLiteral(
                            "Табличная часть станет таблицей с колонками реквизитов"));
                        connect(onForm, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, entryIndex] {
                                    addExternalTabularSectionToForm(
                                        categoryIndex, objectIndex, entryIndex);
                                });
                        menu.addSeparator();
                        QAction* properties = menu.addAction(
                            QStringLiteral("Свойства табличной части…"));
                        connect(properties, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, entryIndex] {
                                    editExternalTabularSection(categoryIndex, objectIndex,
                                                               entryIndex, true);
                                });
                        QAction* add = menu.addAction(
                            QStringLiteral("Добавить реквизит ТЧ…"));
                        connect(add, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, entryIndex] {
                                    addExternalTabularAttribute(
                                        categoryIndex, objectIndex, entryIndex, true);
                                });
                        menu.addSeparator();
                        QAction* removeSection = menu.addAction(
                            QStringLiteral("Удалить табличную часть…"));
                        connect(removeSection, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, entryIndex] {
                                    removeExternalTabularSection(categoryIndex, objectIndex,
                                                                 entryIndex, true);
                                });
                    }
                    menu.exec(tree_->viewport()->mapToGlobal(anchor));
                    return;
                }
            }
        }
    }

    if (kind == static_cast<int>(TreeNodeKind::Attribute)) {
        // Форма и макет открываются своим действием, как в конфигураторе 1С:
        // двойной клик тоже работает, но пункт меню делает это очевидным.
        const QVariant categoryData = item->data(0, CategoryIndexRole);
        const QVariant objectData = item->data(0, ObjectIndexRole);
        const QVariant sectionData = item->data(0, SectionIndexRole);
        const QVariant entryData = item->data(0, EntryIndexRole);
        if (!categoryData.isValid() || !objectData.isValid() || !sectionData.isValid() ||
            !entryData.isValid()) {
            return;
        }
        const int categoryIndex = categoryData.toInt();
        const int objectIndex = objectData.toInt();
        v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
        if (categoryIndex < 0 ||
            categoryIndex >= static_cast<int>(configuration.categories.size())) {
            return;
        }
        v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
        if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
            return;
        }
        v8::metadata::cf::Object& object = category.objects[objectIndex];
        const int sectionIndex = sectionData.toInt();
        if (sectionIndex < 0 || sectionIndex >= static_cast<int>(object.sections.size())) {
            return;
        }
        const v8::metadata::cf::Section& section = object.sections[sectionIndex];
        if (section.kind == v8::metadata::cf::SectionKind::Forms ||
            section.kind == v8::metadata::cf::SectionKind::Templates) {
            QMenu menu(this);
            QAction* action = menu.addAction(
                section.kind == v8::metadata::cf::SectionKind::Forms
                    ? QStringLiteral("Открыть форму")
                    : QStringLiteral("Открыть макет"));
            connect(action, &QAction::triggered, this, [this, item] { openCfEntry(item); });
            // У формы документа и плана обмена есть писатель в базе: имя и
            // удаление правятся тем же путём, что «Создать форму…» (ADR-0094,
            // ADR-0165).  Поля формы документа пока не редактируются — как и у
            // формы плана.
            const int formIndex = entryData.toInt();
            if (section.kind == v8::metadata::cf::SectionKind::Forms &&
                isExternalConfiguration(configuration) && formIndex >= 0 &&
                formIndex < static_cast<int>(section.entries.size())) {
                const QString formName = toQString(section.entries[formIndex].name);
                menu.addSeparator();
                QAction* addAttribute =
                    menu.addAction(QStringLiteral("Добавить реквизит формы…"));
                connect(addAttribute, &QAction::triggered, this,
                        [this, formName] { addExternalFormAttribute(formName); });
                QAction* properties =
                    menu.addAction(QStringLiteral("Свойства формы…"));
                connect(properties, &QAction::triggered, this,
                        [this, categoryIndex, objectIndex, formIndex] {
                            editExternalForm(categoryIndex, objectIndex, formIndex, true);
                        });
                const std::u16string defaultFormUuid = externalDefaultFormUuid(cfPath_);
                const bool defaultForm =
                    !defaultFormUuid.empty() &&
                    v8::base::equalsIgnoreCase(defaultFormUuid,
                                               section.entries[formIndex].guid);
                addExternalFormDefaultAction(
                    &menu, defaultForm,
                    [this, categoryIndex, objectIndex, formIndex] {
                        setExternalFormDefault(categoryIndex, objectIndex, formIndex, true);
                    });
                QAction* removeForm =
                    menu.addAction(QStringLiteral("Удалить форму…"));
                connect(removeForm, &QAction::triggered, this,
                        [this, categoryIndex, objectIndex, formIndex] {
                            removeExternalForm(categoryIndex, objectIndex, formIndex, true);
                        });
            }
            if (section.kind == v8::metadata::cf::SectionKind::Forms && formIndex >= 0 &&
                formIndex < static_cast<int>(section.entries.size()) &&
                (object.typeTitle == u"Документ" || object.typeTitle == u"План обмена")) {
                const QString objectName = toQString(object.name);
                const QString formName = toQString(section.entries[formIndex].name);
                menu.addSeparator();
                if (object.typeTitle == u"Документ") {
                    // Поля и группы формы документа правятся теми же
                    // писателями, что у формы справочника: владелец формы
                    // ищется по имени среди справочников и документов.
                    addFormElementsMenu(menu, objectName, formName);
                    menu.addSeparator();
                }
                QAction* rename = menu.addAction(QStringLiteral("Переименовать форму…"));
                QAction* removeForm = menu.addAction(QStringLiteral("Удалить форму…"));
                if (object.typeTitle == u"Документ") {
                    connect(rename, &QAction::triggered, this,
                            [this, objectName, formName] {
                                renameDocumentForm(objectName, formName);
                            });
                    connect(removeForm, &QAction::triggered, this,
                            [this, objectName, formName] {
                                deleteDocumentForm(objectName, formName);
                            });
                } else {
                    connect(rename, &QAction::triggered, this,
                            [this, objectName, formName] {
                                renameExchangePlanForm(objectName, formName);
                            });
                    connect(removeForm, &QAction::triggered, this,
                            [this, objectName, formName] {
                                deleteExchangePlanForm(objectName, formName);
                            });
                }
            }
            if (section.kind == v8::metadata::cf::SectionKind::Templates && formIndex >= 0 &&
                formIndex < static_cast<int>(section.entries.size()) &&
                v8::metadata::isTemplateOwnerKind(object.typeTitle)) {
                // Удаление макета из дерева: платформа это позволяет, API
                // появилось в ADR-0172 (продолжение); подтверждение и бэкап
                // базы — как у остальных записей.
                menu.addSeparator();
                if (isExternalConfiguration(configuration)) {
                    QAction* properties = menu.addAction(QStringLiteral("Свойства макета…"));
                    connect(properties, &QAction::triggered, this,
                            [this, categoryIndex, objectIndex, formIndex] {
                                editExternalTemplate(categoryIndex, objectIndex, formIndex, true);
                            });
                }
                QAction* removeTemplate = menu.addAction(QStringLiteral("Удалить макет…"));
                const QString ownerTitle = toQString(object.typeTitle);
                const QString ownerName = toQString(object.name);
                const QString templateName = toQString(section.entries[formIndex].name);
                connect(removeTemplate, &QAction::triggered, this,
                        [this, ownerTitle, ownerName, templateName] {
                            deleteObjectTemplateFromTree(ownerTitle, ownerName, templateName);
                        });
            }
            menu.exec(tree_->viewport()->mapToGlobal(anchor));
            return;
        }
        // Реквизиты справочника и табличных частей обрабатываются ниже, в
        // общем разборе узла-реквизита; раньше здесь стоял return, из-за чего
        // меню ТЧ не открывалось вовсе.
    }

    if (kind == static_cast<int>(TreeNodeKind::Category) && isCatalogBranch(item)) {
        // 1С создаёт объекты тем же пунктом меню ветки коллекции; пока из
        // всех коллекций запись есть у справочников (ADR-0032).
        QMenu menu(this);
        QAction* action = menu.addAction(QStringLiteral("Добавить справочник…"));
        connect(action, &QAction::triggered, this, [this] { addCatalogFromTree(); });
        menu.exec(tree_->viewport()->mapToGlobal(anchor));
        return;
    }

    if (kind == static_cast<int>(TreeNodeKind::Category) &&
        item->data(0, ItemGuidRole).toString() ==
            QStringLiteral("15794563-ccec-41f6-a83c-ec5f7b9a5bc1")) {
        QMenu menu(this);
        QAction* action = menu.addAction(QStringLiteral("Добавить общий реквизит…"));
        connect(action, &QAction::triggered, this, [this] { addCommonAttributeFromTree(); });
        menu.exec(tree_->viewport()->mapToGlobal(anchor));
        return;
    }

    if (kind == static_cast<int>(TreeNodeKind::Category) &&
        item->data(0, ItemGuidRole).toString() ==
            QStringLiteral("857c4a91-e5f4-4fac-86ec-787626f1c108")) {
        QMenu menu(this);
        QAction* action = menu.addAction(QStringLiteral("Добавить план обмена…"));
        connect(action, &QAction::triggered, this, [this] { addExchangePlanFromTree(); });
        menu.exec(tree_->viewport()->mapToGlobal(anchor));
        return;
    }

    if (kind == static_cast<int>(TreeNodeKind::Category) &&
        item->data(0, ItemGuidRole).toString() ==
            QStringLiteral("3e7bfcc0-067d-11d6-a3c7-0050bae0a776")) {
        QMenu menu(this);
        QAction* action = menu.addAction(QStringLiteral("Добавить критерий отбора…"));
        connect(action, &QAction::triggered, this, [this] { addFilterCriterionFromTree(); });
        menu.exec(tree_->viewport()->mapToGlobal(anchor));
        return;
    }

    if (kind == static_cast<int>(TreeNodeKind::Category) &&
        item->data(0, ItemGuidRole).toString() ==
            QStringLiteral("4e828da6-0f44-4b5b-b1c0-a2b3cfe7bdcc")) {
        QMenu menu(this);
        QAction* action = menu.addAction(QStringLiteral("Добавить подписку на событие…"));
        connect(action, &QAction::triggered, this, [this] { addEventSubscriptionFromTree(); });
        menu.exec(tree_->viewport()->mapToGlobal(anchor));
        return;
    }

    if (kind == static_cast<int>(TreeNodeKind::Category) &&
        item->data(0, ItemGuidRole).toString() ==
            QStringLiteral("11bdaf85-d5ad-4d91-bb24-aa0eee139052")) {
        QMenu menu(this);
        QAction* action = menu.addAction(QStringLiteral("Добавить регламентное задание…"));
        connect(action, &QAction::triggered, this, [this] { addScheduledJobFromTree(); });
        menu.exec(tree_->viewport()->mapToGlobal(anchor));
        return;
    }

    // Ветка вида, описанного общим движком: подпись и вид берутся из реестра,
    // отдельного кода для нового вида не нужно (ADR-0103).
    if (kind == static_cast<int>(TreeNodeKind::Category)) {
        const v8::metadata::ObjectKindInfo* genericKind =
            v8::metadata::findObjectKindByCollection(
                item->data(0, ItemGuidRole).toString().toStdU16String());
        if (genericKind != nullptr) {
            QMenu menu(this);
            QAction* action = menu.addAction(toQString(genericKind->addActionTitle));
            const std::u16string kindId = genericKind->id;
            connect(action, &QAction::triggered, this,
                    [this, kindId] { addObjectKindFromTree(kindId); });
            menu.exec(tree_->viewport()->mapToGlobal(anchor));
            return;
        }
    }

    if (kind == static_cast<int>(TreeNodeKind::Category) &&
        item->data(0, ItemGuidRole).toString() ==
            QStringLiteral("24c43748-c938-45d0-8d14-01424a72b11e")) {
        QMenu menu(this);
        QAction* action = menu.addAction(QStringLiteral("Добавить параметр сеанса…"));
        connect(action, &QAction::triggered, this, [this] { addSessionParameterFromTree(); });
        menu.exec(tree_->viewport()->mapToGlobal(anchor));
        return;
    }

    if (kind == static_cast<int>(TreeNodeKind::Category) &&
        item->data(0, ItemGuidRole).toString() == QStringLiteral("0fe48980-252d-11d6-a3c7-0050bae0a776")) {
        QMenu menu(this);
        QAction* action = menu.addAction(QStringLiteral("Добавить общий модуль…"));
        connect(action, &QAction::triggered, this, [this] { addCommonModuleFromTree(); });
        menu.exec(tree_->viewport()->mapToGlobal(anchor));
        return;
    }

    if (kind == static_cast<int>(TreeNodeKind::Section) && cfReader_ != nullptr) {
        const QVariant categoryData = item->data(0, CategoryIndexRole);
        const QVariant objectData = item->data(0, ObjectIndexRole);
        const QVariant sectionData = item->data(0, SectionIndexRole);
        if (categoryData.isValid() && objectData.isValid() && sectionData.isValid()) {
            v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
            const int categoryIndex = categoryData.toInt();
            const int objectIndex = objectData.toInt();
            if (categoryIndex >= 0 &&
                categoryIndex < static_cast<int>(configuration.categories.size()) &&
                objectIndex >= 0 &&
                objectIndex < static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
                const v8::metadata::cf::Object& object =
                    configuration.categories[categoryIndex].objects[objectIndex];
                const int sectionIndex = sectionData.toInt();
                if (object.typeTitle == u"План обмена" && sectionIndex >= 0 &&
                    sectionIndex < static_cast<int>(object.sections.size()) &&
                    (object.sections[sectionIndex].kind ==
                         v8::metadata::cf::SectionKind::TabularSections ||
                     object.sections[sectionIndex].kind ==
                         v8::metadata::cf::SectionKind::Commands)) {
                    QMenu menu(this);
                    if (object.sections[sectionIndex].kind ==
                        v8::metadata::cf::SectionKind::TabularSections) {
                        QAction* add = menu.addAction(QStringLiteral("Добавить табличную часть…"));
                        connect(add, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex] {
                                    addExchangePlanTabularSection(categoryIndex, objectIndex, true);
                                });
                        const auto& sectionEntries = object.sections[sectionIndex].entries;
                        if (!sectionEntries.empty()) {
                            QMenu* attributes =
                                menu.addMenu(QStringLiteral("Добавить реквизит ТЧ…"));
                            for (int i = 0; i < static_cast<int>(sectionEntries.size()); ++i) {
                                const QString tabularName = toQString(sectionEntries[i].name);
                                QAction* action = attributes->addAction(tabularName);
                                connect(action, &QAction::triggered, this,
                                        [this, categoryIndex, objectIndex, i] {
                                            addExchangePlanTabularAttribute(
                                                categoryIndex, objectIndex, i, true);
                                        });
                            }
                        }
                    } else {
                        QAction* command = menu.addAction(QStringLiteral("Добавить команду…"));
                        connect(command, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex] {
                                    addExchangePlanCommand(categoryIndex, objectIndex, true);
                                });
                    }
                    menu.exec(tree_->viewport()->mapToGlobal(anchor));
                    return;
                }
            }
        }
    }

    // Графы журнала документов: раздел «Графы» создаёт новую графу, как раздел
    // «Реквизиты» у 1С (ADR-0117).
    if (kind == static_cast<int>(TreeNodeKind::Section) && cfReader_ != nullptr) {
        const QVariant categoryData = item->data(0, CategoryIndexRole);
        const QVariant objectData = item->data(0, ObjectIndexRole);
        const QVariant sectionData = item->data(0, SectionIndexRole);
        if (categoryData.isValid() && objectData.isValid() && sectionData.isValid()) {
            v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
            const int categoryIndex = categoryData.toInt();
            const int objectIndex = objectData.toInt();
            if (categoryIndex >= 0 &&
                categoryIndex < static_cast<int>(configuration.categories.size()) &&
                objectIndex >= 0 &&
                objectIndex <
                    static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
                const v8::metadata::cf::Object& object =
                    configuration.categories[categoryIndex].objects[objectIndex];
                const int sectionIndex = sectionData.toInt();
                if (object.typeTitle == u"Журнал документов" && sectionIndex >= 0 &&
                    sectionIndex < static_cast<int>(object.sections.size()) &&
                    object.sections[sectionIndex].kind ==
                        v8::metadata::cf::SectionKind::JournalColumns) {
                    QMenu menu(this);
                    QAction* add = menu.addAction(QStringLiteral("Добавить графу…"));
                    connect(add, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
                        addDocumentJournalColumn(categoryIndex, objectIndex, true);
                    });
                    menu.exec(tree_->viewport()->mapToGlobal(anchor));
                    return;
                }
            }
        }
    }

    // Раздел «Макеты» справочника, документа, отчёта и обработки создаёт макет
    // объекта — описатель и пустое тело пишет движок (P6, ADR-0172).
    if (kind == static_cast<int>(TreeNodeKind::Section) && cfReader_ != nullptr) {
        const QVariant categoryData = item->data(0, CategoryIndexRole);
        const QVariant objectData = item->data(0, ObjectIndexRole);
        const QVariant sectionData = item->data(0, SectionIndexRole);
        if (categoryData.isValid() && objectData.isValid() && sectionData.isValid()) {
            v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
            const int categoryIndex = categoryData.toInt();
            const int objectIndex = objectData.toInt();
            if (categoryIndex >= 0 &&
                categoryIndex < static_cast<int>(configuration.categories.size()) &&
                objectIndex >= 0 &&
                objectIndex <
                    static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
                const v8::metadata::cf::Object& object =
                    configuration.categories[categoryIndex].objects[objectIndex];
                const int sectionIndex = sectionData.toInt();
                if (v8::metadata::isTemplateOwnerKind(object.typeTitle) && sectionIndex >= 0 &&
                    sectionIndex < static_cast<int>(object.sections.size()) &&
                    object.sections[sectionIndex].kind ==
                        v8::metadata::cf::SectionKind::Templates) {
                    QMenu menu(this);
                    QAction* add = menu.addAction(QStringLiteral("Добавить макет…"));
                    connect(add, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
                        addObjectTemplateFromTree(categoryIndex, objectIndex);
                    });
                    menu.exec(tree_->viewport()->mapToGlobal(anchor));
                    return;
                }
            }
        }
    }

    if (kind != static_cast<int>(TreeNodeKind::Object) &&
        kind != static_cast<int>(TreeNodeKind::Attribute)) {
        return;
    }

    if (kind == static_cast<int>(TreeNodeKind::Attribute)) {
        const QVariant categoryData = item->data(0, CategoryIndexRole);
        const QVariant objectData = item->data(0, ObjectIndexRole);
        const QVariant sectionData = item->data(0, SectionIndexRole);
        const QVariant entryData = item->data(0, EntryIndexRole);
        if (categoryData.isValid() && objectData.isValid() && sectionData.isValid() &&
            entryData.isValid() && cfReader_ != nullptr) {
            v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
            const int categoryIndex = categoryData.toInt();
            if (categoryIndex >= 0 &&
                categoryIndex < static_cast<int>(configuration.categories.size())) {
                v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
                const int objectIndex = objectData.toInt();
                const int sectionIndex = sectionData.toInt();
                if (objectIndex >= 0 && objectIndex < static_cast<int>(category.objects.size()) &&
                    category.objects[objectIndex].typeTitle == u"План обмена" &&
                    sectionIndex >= 0 &&
                    sectionIndex < static_cast<int>(category.objects[objectIndex].sections.size()) &&
                    category.objects[objectIndex].sections[sectionIndex].kind ==
                        v8::metadata::cf::SectionKind::Attributes) {
                    QMenu menu(this);
                    QAction* properties =
                        menu.addAction(QStringLiteral("Свойства реквизита…"));
                    connect(properties, &QAction::triggered, this,
                            [this, categoryIndex, objectIndex, entryData] {
                                editExchangePlanAttribute(categoryIndex, objectIndex,
                                                          entryData.toInt(), true);
                            });
                    QAction* remove =
                        menu.addAction(QStringLiteral("Удалить реквизит…"));
                    connect(remove, &QAction::triggered, this,
                            [this, categoryIndex, objectIndex, entryData] {
                                removeExchangePlanAttribute(categoryIndex, objectIndex,
                                                            entryData.toInt(), true);
                            });
                    menu.exec(tree_->viewport()->mapToGlobal(anchor));
                    return;
                }
            }
        }
    }

    // Команды плана обмена.
    if (kind == static_cast<int>(TreeNodeKind::Attribute)) {
        const QVariant categoryData = item->data(0, CategoryIndexRole);
        const QVariant objectData = item->data(0, ObjectIndexRole);
        const QVariant sectionData = item->data(0, SectionIndexRole);
        const QVariant entryData = item->data(0, EntryIndexRole);
        if (categoryData.isValid() && objectData.isValid() && sectionData.isValid() &&
            entryData.isValid() && cfReader_ != nullptr) {
            v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
            const int categoryIndex = categoryData.toInt();
            const int objectIndex = objectData.toInt();
            if (categoryIndex >= 0 &&
                categoryIndex < static_cast<int>(configuration.categories.size()) &&
                objectIndex >= 0 &&
                objectIndex < static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
                const v8::metadata::cf::Object& object =
                    configuration.categories[categoryIndex].objects[objectIndex];
                const int sectionIndex = sectionData.toInt();
                if (object.typeTitle == u"План обмена" && sectionIndex >= 0 &&
                    sectionIndex < static_cast<int>(object.sections.size()) &&
                    object.sections[sectionIndex].kind ==
                        v8::metadata::cf::SectionKind::Commands) {
                    const int commandIndex = entryData.toInt();
                    if (commandIndex >= 0 &&
                        commandIndex < static_cast<int>(
                                            object.sections[sectionIndex].entries.size())) {
                        const QString name = toQString(
                            object.sections[sectionIndex].entries[commandIndex].name);
                        QMenu menu(this);
                        QAction* module = menu.addAction(QStringLiteral("Модуль команды…"));
                        connect(module, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, commandIndex] {
                                    openExchangePlanCommandModule(categoryIndex, objectIndex,
                                                                  commandIndex);
                                });
                        QAction* edit = menu.addAction(QStringLiteral("Свойства команды…"));
                        connect(edit, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, commandIndex] {
                                    editExchangePlanCommand(categoryIndex, objectIndex,
                                                            commandIndex, true);
                                });
                        QAction* remove = menu.addAction(QStringLiteral("Удалить команду…"));
                        connect(remove, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, commandIndex] {
                                    removeExchangePlanCommand(categoryIndex, objectIndex,
                                                              commandIndex, true);
                                });
                        menu.addSeparator();
                        QAction* add = menu.addAction(QStringLiteral("Добавить команду…"));
                        connect(add, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex] {
                                    addExchangePlanCommand(categoryIndex, objectIndex, true);
                                });
                        menu.exec(tree_->viewport()->mapToGlobal(anchor));
                        return;
                    }
                }
            }
        }
    }

    // Реквизит документа: свойства и удаление, как у реквизита справочника
    // (ADR-0115).  Документ пишет реквизиты сам, поэтому платформа не нужна.
    if (kind == static_cast<int>(TreeNodeKind::Attribute)) {
        const QVariant documentCategory = item->data(0, CategoryIndexRole);
        const QVariant documentObject = item->data(0, ObjectIndexRole);
        const QVariant documentSection = item->data(0, SectionIndexRole);
        const QVariant documentEntry = item->data(0, EntryIndexRole);
        if (documentCategory.isValid() && documentObject.isValid() && documentSection.isValid() &&
            documentEntry.isValid() && cfReader_ != nullptr) {
            v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
            const int categoryIndex = documentCategory.toInt();
            if (categoryIndex >= 0 &&
                categoryIndex < static_cast<int>(configuration.categories.size())) {
                v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
                const int objectIndex = documentObject.toInt();
                if (objectIndex >= 0 && objectIndex < static_cast<int>(category.objects.size()) &&
                    category.objects[objectIndex].typeTitle == u"Документ") {
                    v8::metadata::cf::Object& object = category.objects[objectIndex];
                    const int sectionIndex = documentSection.toInt();
                    if (sectionIndex >= 0 &&
                        sectionIndex < static_cast<int>(object.sections.size()) &&
                        object.sections[sectionIndex].kind ==
                            v8::metadata::cf::SectionKind::Attributes) {
                        QMenu menu(this);
                        QAction* properties =
                            menu.addAction(QStringLiteral("Свойства реквизита…"));
                        connect(properties, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, documentEntry] {
                                    editDocumentAttribute(categoryIndex, objectIndex,
                                                          documentEntry.toInt(), true);
                                });
                        QAction* remove =
                            menu.addAction(QStringLiteral("Удалить реквизит…"));
                        connect(remove, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, documentEntry] {
                                    removeDocumentAttribute(categoryIndex, objectIndex,
                                                            documentEntry.toInt(), true);
                                });
                        menu.exec(tree_->viewport()->mapToGlobal(anchor));
                        return;
                    }
                }
            }
        }
    }

    // Графа журнала документов: свойства и удаление, как у реквизита документа
    // (ADR-0117).  Журнал пишет графы сам, поэтому платформа не нужна.
    if (kind == static_cast<int>(TreeNodeKind::Attribute)) {
        const QVariant columnCategory = item->data(0, CategoryIndexRole);
        const QVariant columnObject = item->data(0, ObjectIndexRole);
        const QVariant columnSection = item->data(0, SectionIndexRole);
        const QVariant columnEntry = item->data(0, EntryIndexRole);
        if (columnCategory.isValid() && columnObject.isValid() && columnSection.isValid() &&
            columnEntry.isValid() && cfReader_ != nullptr) {
            v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
            const int categoryIndex = columnCategory.toInt();
            if (categoryIndex >= 0 &&
                categoryIndex < static_cast<int>(configuration.categories.size())) {
                v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
                const int objectIndex = columnObject.toInt();
                if (objectIndex >= 0 && objectIndex < static_cast<int>(category.objects.size()) &&
                    category.objects[objectIndex].typeTitle == u"Журнал документов") {
                    v8::metadata::cf::Object& object = category.objects[objectIndex];
                    const int sectionIndex = columnSection.toInt();
                    if (sectionIndex >= 0 &&
                        sectionIndex < static_cast<int>(object.sections.size()) &&
                        object.sections[sectionIndex].kind ==
                            v8::metadata::cf::SectionKind::JournalColumns) {
                        QMenu menu(this);
                        QAction* properties =
                            menu.addAction(QStringLiteral("Свойства графы…"));
                        connect(properties, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, columnEntry] {
                                    editDocumentJournalColumn(categoryIndex, objectIndex,
                                                              columnEntry.toInt(), true);
                                });
                        QAction* remove = menu.addAction(QStringLiteral("Удалить графу…"));
                        connect(remove, &QAction::triggered, this,
                                [this, categoryIndex, objectIndex, columnEntry] {
                                    removeDocumentJournalColumn(categoryIndex, objectIndex,
                                                                columnEntry.toInt(), true);
                                });
                        menu.exec(tree_->viewport()->mapToGlobal(anchor));
                        return;
                    }
                }
            }
        }
    }

    // Реквизит справочника: своя палитра, как «Свойства» у реквизита в 1С.
    if (kind == static_cast<int>(TreeNodeKind::Attribute)) {
        const QVariant categoryData = item->data(0, CategoryIndexRole);
        const QVariant objectData = item->data(0, ObjectIndexRole);
        const QVariant sectionData = item->data(0, SectionIndexRole);
        const QVariant entryData = item->data(0, EntryIndexRole);
        if (categoryData.isValid() && objectData.isValid() && sectionData.isValid() &&
            entryData.isValid() && cfReader_ != nullptr) {
            v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
            const int categoryIndex = categoryData.toInt();
            if (categoryIndex >= 0 &&
                categoryIndex < static_cast<int>(configuration.categories.size())) {
                v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
                const int objectIndex = objectData.toInt();
                if (objectIndex >= 0 && objectIndex < static_cast<int>(category.objects.size()) &&
                    category.objects[objectIndex].typeTitle == u"Справочник") {
                    v8::metadata::cf::Object& object = category.objects[objectIndex];
                    const int sectionIndex = sectionData.toInt();
                    if (sectionIndex >= 0 &&
                        sectionIndex < static_cast<int>(object.sections.size()) &&
                        object.sections[sectionIndex].kind ==
                            v8::metadata::cf::SectionKind::Forms) {
                        const int formIndex = entryData.toInt();
                        if (formIndex < 0 ||
                            formIndex >= static_cast<int>(
                                             object.sections[sectionIndex].entries.size())) {
                            return;
                        }
                        const QString catalogName = toQString(object.name);
                        const QString formName =
                            toQString(object.sections[sectionIndex].entries[formIndex].name);
                        QMenu formMenu(this);
                        addFormElementsMenu(formMenu, catalogName, formName);
                        formMenu.addSeparator();
                        QAction* rename = formMenu.addAction(QStringLiteral("Переименовать форму…"));
                        connect(rename, &QAction::triggered, this,
                                [this, catalogName, formName] {
                                    renameFormInDatabase(catalogName, formName);
                                });
                        formMenu.addSeparator();
                        QAction* remove = formMenu.addAction(QStringLiteral("Удалить форму…"));
                        connect(remove, &QAction::triggered, this,
                                [this, catalogName, formName] {
                                    deleteFormInDatabase(catalogName, formName);
                                });
                        formMenu.exec(tree_->viewport()->mapToGlobal(anchor));
                        return;
                    }
                    const QVariant childData = item->data(0, ChildEntryIndexRole);
                    if (sectionIndex >= 0 &&
                        sectionIndex < static_cast<int>(object.sections.size()) &&
                        object.sections[sectionIndex].kind ==
                            v8::metadata::cf::SectionKind::TabularSections &&
                        object.typeTitle == u"План обмена") {
                        QMenu tabularMenu(this);
                        if (childData.isValid()) {
                            QAction* removeAttribute =
                                tabularMenu.addAction(QStringLiteral("Удалить реквизит ТЧ…"));
                            connect(removeAttribute, &QAction::triggered, this,
                                    [this, categoryIndex, objectIndex, entryData, childData] {
                                        removeExchangePlanTabularAttribute(
                                            categoryIndex, objectIndex, entryData.toInt(),
                                            childData.toInt(), true);
                                    });
                        } else {
                            QAction* addAttribute = tabularMenu.addAction(
                                QStringLiteral("Добавить реквизит ТЧ…"));
                            connect(addAttribute, &QAction::triggered, this,
                                    [this, categoryIndex, objectIndex, entryData] {
                                        addExchangePlanTabularAttribute(
                                            categoryIndex, objectIndex, entryData.toInt(), true);
                                    });
                            tabularMenu.addSeparator();
                            QAction* removeSection = tabularMenu.addAction(
                                QStringLiteral("Удалить табличную часть…"));
                            connect(removeSection, &QAction::triggered, this,
                                    [this, categoryIndex, objectIndex, entryData] {
                                        removeExchangePlanTabularSection(
                                            categoryIndex, objectIndex, entryData.toInt(), true);
                                    });
                        }
                        tabularMenu.exec(tree_->viewport()->mapToGlobal(anchor));
                        return;
                    }
                    if (sectionIndex >= 0 &&
                        sectionIndex < static_cast<int>(object.sections.size()) &&
                        object.sections[sectionIndex].kind ==
                            v8::metadata::cf::SectionKind::TabularSections &&
                        object.typeTitle == u"Документ") {
                        // ТЧ документа: элемент коллекции `21c53e09-…` и
                        // реквизиты строки — коллекция `888744e1-…` (ADR-0116).
                        QMenu tabularMenu(this);
                        if (childData.isValid()) {
                            QAction* properties = tabularMenu.addAction(
                                QStringLiteral("Свойства реквизита ТЧ…"));
                            connect(properties, &QAction::triggered, this,
                                    [this, categoryIndex, objectIndex, entryData, childData] {
                                        editDocumentTabularAttribute(
                                            categoryIndex, objectIndex, entryData.toInt(),
                                            childData.toInt(), true);
                                    });
                            QAction* removeAttribute =
                                tabularMenu.addAction(QStringLiteral("Удалить реквизит ТЧ…"));
                            connect(removeAttribute, &QAction::triggered, this,
                                    [this, categoryIndex, objectIndex, entryData, childData] {
                                        removeDocumentTabularAttribute(
                                            categoryIndex, objectIndex, entryData.toInt(),
                                            childData.toInt(), true);
                                    });
                        } else {
                            QAction* addAttribute = tabularMenu.addAction(
                                QStringLiteral("Добавить реквизит ТЧ…"));
                            connect(addAttribute, &QAction::triggered, this,
                                    [this, categoryIndex, objectIndex, entryData] {
                                        addDocumentTabularAttribute(
                                            categoryIndex, objectIndex, entryData.toInt(), true);
                                    });
                            tabularMenu.addSeparator();
                            QAction* removeSection = tabularMenu.addAction(
                                QStringLiteral("Удалить табличную часть…"));
                            connect(removeSection, &QAction::triggered, this,
                                    [this, categoryIndex, objectIndex, entryData] {
                                        removeDocumentTabularSection(
                                            categoryIndex, objectIndex, entryData.toInt(), true);
                                    });
                        }
                        tabularMenu.exec(tree_->viewport()->mapToGlobal(anchor));
                        return;
                    }
                    if (sectionIndex >= 0 &&
                        sectionIndex < static_cast<int>(object.sections.size()) &&
                        object.sections[sectionIndex].kind ==
                            v8::metadata::cf::SectionKind::TabularSections) {
                        QMenu tabularMenu(this);
                        if (childData.isValid()) {
                            QAction* properties = tabularMenu.addAction(
                                QStringLiteral("Свойства реквизита ТЧ…"));
                            connect(properties, &QAction::triggered, this,
                                    [this, categoryIndex, objectIndex, sectionIndex, entryData,
                                     childData] {
                                        editTabularSectionAttribute(
                                            categoryIndex, objectIndex, sectionIndex,
                                            entryData.toInt(), childData.toInt(), true);
                                    });
                        } else {
                            QAction* addAttribute = tabularMenu.addAction(
                                QStringLiteral("Добавить реквизит ТЧ…"));
                            connect(addAttribute, &QAction::triggered, this,
                                    [this, categoryIndex, objectIndex, sectionIndex] {
                                        addTabularSectionAttribute(categoryIndex, objectIndex,
                                                                   sectionIndex, true);
                                    });
                            tabularMenu.addSeparator();
                            QAction* removeSection = tabularMenu.addAction(
                                QStringLiteral("Удалить табличную часть…"));
                            connect(removeSection, &QAction::triggered, this,
                                    [this, categoryIndex, objectIndex, sectionIndex] {
                                        removeTabularSection(categoryIndex, objectIndex,
                                                             sectionIndex, true);
                                    });
                        }
                        tabularMenu.exec(tree_->viewport()->mapToGlobal(anchor));
                        return;
                    }
                    QMenu attributeMenu(this);
                    QAction* properties =
                        attributeMenu.addAction(QStringLiteral("Свойства реквизита…"));
                    connect(properties, &QAction::triggered, this,
                            [this, categoryIndex, objectIndex, entryData] {
                                editCatalogAttribute(categoryIndex, objectIndex,
                                                     entryData.toInt(), true);
                            });
                    attributeMenu.exec(tree_->viewport()->mapToGlobal(anchor));
                    return;
                }
            }
        }
    }

    // Объект метаданных: набор модулей зависит от вида объекта, поэтому меню
    // строится из того же описания, что и у конфигуратора 1С (ADR-0016).
    const QVariant categoryData = item->data(0, CategoryIndexRole);
    const QVariant objectData = item->data(0, ObjectIndexRole);
    if (!categoryData.isValid() || !objectData.isValid()) {
        return;
    }
    const int categoryIndex = categoryData.toInt();
    const int objectIndex = objectData.toInt();
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];

    const std::vector<v8::metadata::cf::ObjectModule> modules = cfReader_->objectModules(object);
    const bool opensBody = object.typeTitle == u"Общая форма" || object.typeTitle == u"Общий макет";
    const bool isCatalog = object.typeTitle == u"Справочник";
    const bool isSessionParameter = object.typeTitle == u"Параметр сеанса";
    const bool isCommonAttribute = object.typeTitle == u"Общий реквизит";
    const bool isExchangePlan = object.typeTitle == u"План обмена";
    const bool isFilterCriterion = object.typeTitle == u"Критерий отбора";
    const bool isEventSubscription = object.typeTitle == u"Подписка на событие";
    const bool isScheduledJob = object.typeTitle == u"Регламентное задание";
    const bool isExternal =
        configuration.kind == v8::metadata::cf::ConfigurationKind::ExternalProcessing ||
        configuration.kind == v8::metadata::cf::ConfigurationKind::ExternalReport;
    const v8::metadata::ObjectKindInfo* genericKind =
        v8::metadata::findObjectKind(object.typeTitle);
    if (modules.empty() && !opensBody && !isCatalog && !isSessionParameter &&
        !isCommonAttribute && !isExchangePlan && !isFilterCriterion && !isEventSubscription &&
        !isScheduledJob && !isExternal && genericKind == nullptr) {
        return;
    }

    QMenu menu(this);
    const bool isCommonModule = object.typeTitle == u"Общий модуль";
    if (isCommonModule) {
        QAction* properties = menu.addAction(QStringLiteral("Свойства общего модуля…"));
        connect(properties, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            editCommonModule(categoryIndex, objectIndex, true);
        });
        QAction* removeModule = menu.addAction(QStringLiteral("Удалить общий модуль…"));
        connect(removeModule, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            removeCommonModule(categoryIndex, objectIndex, true);
        });
        if (!modules.empty()) {
            menu.addSeparator();
        }
    }
    if (isSessionParameter) {
        QAction* properties = menu.addAction(QStringLiteral("Свойства параметра сеанса…"));
        connect(properties, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            editSessionParameter(categoryIndex, objectIndex, true);
        });
        if (!modules.empty()) {
            menu.addSeparator();
        }
    }
    if (isCommonAttribute) {
        QAction* properties =
            menu.addAction(QStringLiteral("Свойства общего реквизита…"));
        connect(properties, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            editCommonAttribute(categoryIndex, objectIndex, true);
        });
        QAction* remove =
            menu.addAction(QStringLiteral("Удалить общий реквизит…"));
        connect(remove, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            removeCommonAttribute(categoryIndex, objectIndex, true);
        });
        if (!modules.empty()) {
            menu.addSeparator();
        }
    }
    if (isExchangePlan) {
        QAction* properties = menu.addAction(QStringLiteral("Свойства плана обмена…"));
        connect(properties, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            editExchangePlan(categoryIndex, objectIndex, true);
        });
        QAction* addAttribute = menu.addAction(QStringLiteral("Добавить реквизит…"));
        connect(addAttribute, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            addExchangePlanAttribute(categoryIndex, objectIndex, true);
        });
        const QString planName = toQString(object.name);
        QAction* createForm =
            menu.addAction(QStringLiteral("Создать форму в базе…"));
        connect(createForm, &QAction::triggered, this,
                [this, planName] { createExchangePlanForm(planName); });
        QAction* addTabular =
            menu.addAction(QStringLiteral("Добавить табличную часть…"));
        connect(addTabular, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            addExchangePlanTabularSection(categoryIndex, objectIndex, true);
        });
        QAction* addCommand =
            menu.addAction(QStringLiteral("Добавить команду…"));
        connect(addCommand, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            addExchangePlanCommand(categoryIndex, objectIndex, true);
        });
        QAction* remove = menu.addAction(QStringLiteral("Удалить план обмена…"));
        connect(remove, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            removeExchangePlan(categoryIndex, objectIndex, true);
        });
        if (!modules.empty()) {
            menu.addSeparator();
        }
    }
    if (isFilterCriterion) {
        QAction* properties = menu.addAction(QStringLiteral("Свойства критерия отбора…"));
        connect(properties, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            editFilterCriterion(categoryIndex, objectIndex, true);
        });
        QAction* remove = menu.addAction(QStringLiteral("Удалить критерий отбора…"));
        connect(remove, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            removeFilterCriterion(categoryIndex, objectIndex, true);
        });
        if (!modules.empty()) {
            menu.addSeparator();
        }
    }
    if (isEventSubscription) {
        QAction* properties =
            menu.addAction(QStringLiteral("Свойства подписки на событие…"));
        connect(properties, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            editEventSubscription(categoryIndex, objectIndex, true);
        });
        QAction* remove =
            menu.addAction(QStringLiteral("Удалить подписку на событие…"));
        connect(remove, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            removeEventSubscription(categoryIndex, objectIndex, true);
        });
        if (!modules.empty()) {
            menu.addSeparator();
        }
    }
    if (isScheduledJob) {
        QAction* properties =
            menu.addAction(QStringLiteral("Свойства регламентного задания…"));
        connect(properties, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            editScheduledJob(categoryIndex, objectIndex, true);
        });
        QAction* remove =
            menu.addAction(QStringLiteral("Удалить регламентное задание…"));
        connect(remove, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            removeScheduledJob(categoryIndex, objectIndex, true);
        });
        if (!modules.empty()) {
            menu.addSeparator();
        }
    }
    // Объект вида из общего движка: подписи пунктов тоже из реестра (ADR-0103).
    if (!isExternal && genericKind != nullptr) {
        QAction* properties = menu.addAction(toQString(genericKind->editActionTitle));
        connect(properties, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            editGenericObject(categoryIndex, objectIndex, true);
        });
        QAction* remove = menu.addAction(toQString(genericKind->removeActionTitle));
        connect(remove, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            removeGenericObject(categoryIndex, objectIndex, true);
        });
        // Документ — вид с физической таблицей: реквизит перестраивает её
        // нашим применением без платформы (ADR-0115).
        if (genericKind->id == u"Document") {
            QAction* addAttribute = menu.addAction(QStringLiteral("Добавить реквизит…"));
            connect(addAttribute, &QAction::triggered, this,
                    [this, categoryIndex, objectIndex] {
                        addDocumentAttribute(categoryIndex, objectIndex, true);
                    });
            // Табличная часть документа — своя коллекция описателя и своя
            // таблица `_Document<NN>_VT<M>` (ADR-0116).
            QAction* addTabular = menu.addAction(QStringLiteral("Добавить табличную часть…"));
            connect(addTabular, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
                addDocumentTabularSection(categoryIndex, objectIndex, true);
            });
            // Формы документа — коллекция описателя `fb880e93-…`: пустая форма
            // создаётся нативно и в базе, и в выгрузке (ADR-0165).
            const QString documentName = toQString(object.name);
            QAction* createFormDb =
                menu.addAction(QStringLiteral("Создать форму в базе…"));
            connect(createFormDb, &QAction::triggered, this,
                    [this, documentName] { createDocumentFormInDatabase(documentName); });
            QAction* createFormDump =
                menu.addAction(QStringLiteral("Создать форму в выгрузке…"));
            connect(createFormDump, &QAction::triggered, this,
                    [this, documentName] { createDocumentFormFromDump(documentName); });
        }
        // Журнал документов: графы — своя коллекция описателя, поле таблицы
        // журнала перестраивает то же применение (ADR-0117).
        if (genericKind->id == u"DocumentJournal") {
            QAction* addColumn = menu.addAction(QStringLiteral("Добавить графу…"));
            connect(addColumn, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
                addDocumentJournalColumn(categoryIndex, objectIndex, true);
            });
        }
        if (!modules.empty()) {
            menu.addSeparator();
        }
    }
    if (isExternal) {
        const QString kindTitle = object.typeTitle == u"Отчет"
                                      ? QStringLiteral("внешнего отчёта")
                                      : QStringLiteral("внешней обработки");
        QAction* properties =
            menu.addAction(QStringLiteral("Свойства %1…").arg(kindTitle));
        connect(properties, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            editExternalObject(categoryIndex, objectIndex, true);
        });
        QAction* addAttribute = menu.addAction(QStringLiteral("Добавить реквизит…"));
        connect(addAttribute, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            addExternalAttribute(categoryIndex, objectIndex, true);
        });
        QAction* addTabular = menu.addAction(QStringLiteral("Добавить табличную часть…"));
        connect(addTabular, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            addExternalTabularSection(categoryIndex, objectIndex, true);
        });
        QAction* addForm = menu.addAction(QStringLiteral("Создать форму в файле…"));
        connect(addForm, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            addExternalForm(categoryIndex, objectIndex, true);
        });
        QAction* addTemplate = menu.addAction(QStringLiteral("Добавить макет…"));
        connect(addTemplate, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            addExternalTemplateFromTree(categoryIndex, objectIndex);
        });
        if (!modules.empty()) {
            menu.addSeparator();
        }
    }
    if (isCatalog) {
        // Правка свойств — как «Свойства» у 1С; писатель тот же, что у
        // `v8tool 1cd update` (ADR-0038).
        QAction* edit = menu.addAction(QStringLiteral("Свойства справочника…"));
        connect(edit, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            editCatalog(categoryIndex, objectIndex, true);
        });
        // Реквизит меняет таблицу справочника: правка уходит в неприменённую
        // конфигурацию, применяет её платформа (ADR-0041).
        QAction* addAttribute = menu.addAction(QStringLiteral("Добавить реквизит…"));
        connect(addAttribute, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            addCatalogAttribute(categoryIndex, objectIndex, true);
        });
        QAction* addTabular = menu.addAction(QStringLiteral("Добавить табличную часть…"));
        connect(addTabular, &QAction::triggered, this, [this, categoryIndex, objectIndex] {
            addTabularSection(categoryIndex, objectIndex, true);
        });
        const QString catalogName = toQString(object.name);
        QAction* createFormDb =
            menu.addAction(QStringLiteral("Создать форму в базе…"));
        connect(createFormDb, &QAction::triggered, this,
                [this, catalogName] { createFormInDatabase(catalogName); });
        QAction* createForm =
            menu.addAction(QStringLiteral("Создать форму в выгрузке…"));
        connect(createForm, &QAction::triggered, this,
                [this, catalogName] { createFormFromDump(catalogName); });
        if (opensBody || !modules.empty()) {
            menu.addSeparator();
        }
    }
    if (opensBody) {
        QAction* action =
            menu.addAction(object.typeTitle == u"Общая форма" ? QStringLiteral("Открыть форму")
                                                              : QStringLiteral("Открыть макет"));
        connect(action, &QAction::triggered, this, [this, &object] { openObjectPayload(object); });
        if (!modules.empty()) {
            menu.addSeparator();
        }
    }
    for (int index = 0; index < static_cast<int>(modules.size()); ++index) {
        const v8::metadata::cf::ObjectModule& module = modules[index];
        QAction* action = menu.addAction(openModuleLabel(module.title));
        // 1С разрешает открыть модуль всегда: незаполненный модуль
        // открывается пустым.  Здесь так же, иначе половина пунктов меню
        // оказалась бы недоступна у обычных объектов.
        if (!module.present) {
            action->setToolTip(QStringLiteral("Модуль не заполнен"));
        }
        connect(action, &QAction::triggered, this, [this, categoryIndex, objectIndex, index] {
            openObjectModule(categoryIndex, objectIndex, index);
        });
    }
    menu.exec(tree_->viewport()->mapToGlobal(anchor));
}

bool MainWindow::isCatalogBranch(const QTreeWidgetItem* item) const {
    if (item == nullptr) {
        return false;
    }
    const CfCatalog::CategoryInfo* info =
        CfCatalog::category(item->data(0, ItemGuidRole).toString());
    return info != nullptr && info->typeTitle == QStringLiteral("Справочник");
}

bool MainWindow::catalogNameTaken(const QString& name) const {
    if (cfReader_ == nullptr) {
        return false;
    }
    const QString wanted = name.trimmed();
    for (const v8::metadata::cf::Category& category : cfReader_->configuration().categories) {
        if (category.typeTitle != u"Справочник") {
            continue;
        }
        for (const v8::metadata::cf::Object& object : category.objects) {
            if (toQString(object.name).compare(wanted, Qt::CaseInsensitive) == 0) {
                return true;
            }
        }
    }
    return false;
}

namespace {

v8::metadata::AttributeKind sessionKindFromDialog(int value) {
    switch (value) {
    case 1:
        return v8::metadata::AttributeKind::Number;
    case 2:
        return v8::metadata::AttributeKind::Date;
    case 3:
        return v8::metadata::AttributeKind::Boolean;
    case 4:
        return v8::metadata::AttributeKind::Reference;
    default:
        return v8::metadata::AttributeKind::String;
    }
}

QStringList sessionCatalogNames(const v8::metadata::cf::Configuration& configuration) {
    QStringList names;
    for (const v8::metadata::cf::Category& category : configuration.categories) {
        if (category.typeTitle != u"Справочник") {
            continue;
        }
        for (const v8::metadata::cf::Object& object : category.objects) {
            names << toQString(object.name);
        }
    }
    names.sort();
    return names;
}

int sessionDialogKind(v8::metadata::AttributeKind kind) {
    switch (kind) {
    case v8::metadata::AttributeKind::Number:
        return 1;
    case v8::metadata::AttributeKind::Date:
        return 2;
    case v8::metadata::AttributeKind::Boolean:
        return 3;
    case v8::metadata::AttributeKind::Reference:
        return 4;
    default:
        return 0;
    }
}

}  // namespace

bool MainWindow::addSessionParameterFromTree() {
    if (cfReader_ == nullptr) {
        return false;
    }
    SessionParameterDialog dialog(sessionCatalogNames(cfReader_->configuration()), this);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::SessionParameterDraft draft;
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.comment = dialog.comment().toStdU16String();
    draft.kind = sessionKindFromDialog(dialog.kind());
    draft.digits = static_cast<std::uint32_t>(dialog.digits());
    draft.fraction = static_cast<std::uint32_t>(dialog.fraction());
    draft.referenceName = dialog.reference().toStdU16String();
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Параметр сеанса"), toQString(failure));
        return false;
    }
    v8::metadata::SessionParameterResult result;
    if (!v8::metadata::addSessionParameter(*editor, draft, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Параметр сеанса"), toQString(failure));
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Параметр сеанса «%1» создан").arg(toQString(result.name)));
    appendConfigurationBootstrapOutput(result.configurationCreated, result.cachesReset);
    return true;
}

bool MainWindow::editSessionParameter(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Параметр сеанса") {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    std::vector<v8::metadata::SessionParameterInfo> parameters;
    std::u16string failure;
    if (!v8::metadata::listSessionParameters(database, &parameters, &failure)) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Параметр сеанса"), toQString(failure));
        }
        return false;
    }
    const auto found = std::find_if(parameters.begin(), parameters.end(),
                                    [&](const auto& item) {
                                        return v8::base::equalsIgnoreCase(item.uuid, object.guid);
                                    });
    if (found == parameters.end()) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Параметр сеанса"),
                                 QStringLiteral("Параметр не найден в конфигурации"));
        }
        return false;
    }
    SessionParameterDialog dialog(sessionCatalogNames(configuration), this);
    dialog.setValues(toQString(found->name), toQString(found->synonym),
                     toQString(found->comment), sessionDialogKind(found->kind),
                     static_cast<int>(found->digits), static_cast<int>(found->fraction),
                     toQString(found->referenceNames.empty() ? std::u16string()
                                                             : found->referenceNames.front()));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::SessionParameterUpdate update;
    update.uuid = found->uuid;
    update.newName = dialog.name().toStdU16String();
    update.synonym = dialog.synonym().toStdU16String();
    update.comment = dialog.comment().toStdU16String();
    update.kind = sessionKindFromDialog(dialog.kind());
    update.digits = static_cast<std::uint32_t>(dialog.digits());
    update.fraction = static_cast<std::uint32_t>(dialog.fraction());
    update.referenceName = dialog.reference().toStdU16String();
    update.referenceTypeUuids = found->referenceTypeUuids;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Параметр сеанса"), toQString(failure));
        }
        return false;
    }
    v8::metadata::SessionParameterResult result;
    if (!v8::metadata::updateSessionParameter(*editor, update, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Параметр сеанса"), toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Параметр сеанса «%1» сохранён").arg(toQString(result.name)));
    return true;
}

bool MainWindow::addFilterCriterionFromTree() {
    if (cfReader_ == nullptr) {
        return false;
    }
    // Пустая коллекция не попадает в `configuration.categories`: её просто
    // нет в разобранной конфигурации.  Не требуем наличия категории, иначе
    // первый критерий в новой базе нельзя создать из дерева.
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    FilterCriterionDialog dialog(sessionCatalogNames(configuration), this);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::FilterCriterionDraft draft;
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.comment = dialog.comment().toStdU16String();
    draft.types.push_back(dialog.type().toStdU16String());
    for (const QString& path : dialog.content()) {
        draft.content.push_back(path.toStdU16String());
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Критерий отбора"), toQString(failure));
        return false;
    }
    v8::metadata::FilterCriterionResult result;
    if (!v8::metadata::addFilterCriterion(*editor, draft, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Критерий отбора"), toQString(failure));
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Критерий отбора «%1» создан").arg(toQString(result.name)));
    appendConfigurationBootstrapOutput(result.configurationCreated, result.cachesReset);
    return true;
}

bool MainWindow::editFilterCriterion(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Критерий отбора") {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    v8::metadata::FilterCriterionInfo info;
    std::u16string failure;
    if (!v8::metadata::readFilterCriterion(database, object.name, &info, &failure)) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Критерий отбора"), toQString(failure));
        }
        return false;
    }
    QStringList types;
    for (const std::u16string& type : info.types) {
        types << toQString(type);
    }
    QStringList content;
    for (const std::u16string& path : info.content) {
        content << toQString(path);
    }
    FilterCriterionDialog dialog(sessionCatalogNames(configuration), this);
    dialog.setValues(toQString(info.name), toQString(info.synonym), toQString(info.comment),
                     types.value(0), content);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::FilterCriterionUpdate update;
    update.name = info.name;
    update.newName = dialog.name().toStdU16String();
    update.synonym = dialog.synonym().toStdU16String();
    update.comment = dialog.comment().toStdU16String();
    update.types.push_back(dialog.type().toStdU16String());
    for (const QString& path : dialog.content()) {
        update.content.push_back(path.toStdU16String());
    }
    update.updateTypes = true;
    update.updateContent = true;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Критерий отбора"), toQString(failure));
        }
        return false;
    }
    v8::metadata::FilterCriterionResult result;
    if (!v8::metadata::updateFilterCriterion(*editor, update, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Критерий отбора"), toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Критерий отбора «%1» сохранён").arg(toQString(result.name)));
    return true;
}

bool MainWindow::removeFilterCriterion(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Критерий отбора") {
        return false;
    }
    const QString name = toQString(object.name);
    const std::u16string objectName = object.name;
    if (interactive &&
        QMessageBox::question(this, QStringLiteral("Удалить критерий отбора"),
                              QStringLiteral("Удалить критерий «%1»?").arg(name)) !=
            QMessageBox::Yes) {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        return false;
    }
    if (!v8::metadata::removeFilterCriterion(*editor, objectName, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Критерий отбора"), toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Критерий отбора «%1» удалён").arg(name));
    return true;
}

bool MainWindow::addEventSubscriptionFromTree() {
    if (cfReader_ == nullptr) {
        return false;
    }
    // См. комментарий в addFilterCriterionFromTree: пустая коллекция
    // отсутствует в списке категорий, но первый объект всё равно должен
    // создаваться из дерева.
    EventSubscriptionDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::EventSubscriptionDraft draft;
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.comment = dialog.comment().toStdU16String();
    for (const QString& source : dialog.sources()) {
        draft.sources.push_back(source.toStdU16String());
    }
    draft.event = dialog.event().toStdU16String();
    draft.handler = dialog.handler().toStdU16String();
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Подписка на событие"), toQString(failure));
        return false;
    }
    v8::metadata::EventSubscriptionResult result;
    if (!v8::metadata::addEventSubscription(*editor, draft, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Подписка на событие"), toQString(failure));
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Подписка на событие «%1» создана").arg(toQString(result.name)));
    appendConfigurationBootstrapOutput(result.configurationCreated, result.cachesReset);
    return true;
}

bool MainWindow::editEventSubscription(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Подписка на событие") {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    v8::metadata::EventSubscriptionInfo info;
    std::u16string failure;
    if (!v8::metadata::readEventSubscription(database, object.name, &info, &failure)) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Подписка на событие"),
                                 toQString(failure));
        }
        return false;
    }
    QStringList sources;
    for (const std::u16string& source : info.sources) {
        sources << toQString(source);
    }
    EventSubscriptionDialog dialog(this);
    dialog.setValues(toQString(info.name), toQString(info.synonym), toQString(info.comment),
                     sources, toQString(info.event), toQString(info.handler));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::EventSubscriptionUpdate update;
    update.name = info.name;
    update.newName = dialog.name().toStdU16String();
    update.synonym = dialog.synonym().toStdU16String();
    update.comment = dialog.comment().toStdU16String();
    for (const QString& source : dialog.sources()) {
        update.sources.push_back(source.toStdU16String());
    }
    update.event = dialog.event().toStdU16String();
    update.handler = dialog.handler().toStdU16String();
    update.updateSources = true;
    update.updateEvent = true;
    update.updateHandler = true;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Подписка на событие"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::EventSubscriptionResult result;
    if (!v8::metadata::updateEventSubscription(*editor, update, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Подписка на событие"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Подписка на событие «%1» сохранена").arg(toQString(result.name)));
    return true;
}

bool MainWindow::removeEventSubscription(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Подписка на событие") {
        return false;
    }
    const QString name = toQString(object.name);
    const std::u16string objectName = object.name;
    if (interactive &&
        QMessageBox::question(this, QStringLiteral("Удалить подписку на событие"),
                              QStringLiteral("Удалить подписку «%1»?").arg(name)) !=
            QMessageBox::Yes) {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        return false;
    }
    if (!v8::metadata::removeEventSubscription(*editor, objectName, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Подписка на событие"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Подписка на событие «%1» удалена").arg(name));
    return true;
}

bool MainWindow::addScheduledJobFromTree() {
    if (cfReader_ == nullptr) {
        return false;
    }
    ScheduledJobDialog dialog(this);
    dialog.setValues(ScheduledJobForm{}, false, false);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    const ScheduledJobForm form = dialog.form();
    v8::metadata::ScheduledJobDraft draft;
    draft.name = form.name.toStdU16String();
    draft.synonym = form.synonym.toStdU16String();
    draft.comment = form.comment.toStdU16String();
    draft.key = form.key.toStdU16String();
    draft.description = form.description.toStdU16String();
    draft.method = form.method.toStdU16String();
    draft.use = form.use;
    draft.predefined = form.predefined;
    draft.restartCountOnFailure = form.restartCount;
    draft.restartIntervalOnFailure = form.restartInterval;
    draft.schedule = scheduleFromForm(form);
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Регламентное задание"), toQString(failure));
        return false;
    }
    v8::metadata::ScheduledJobResult result;
    if (!v8::metadata::addScheduledJob(*editor, draft, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Регламентное задание"), toQString(failure));
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Регламентное задание «%1» создано").arg(toQString(result.name)));
    appendConfigurationBootstrapOutput(result.configurationCreated, result.cachesReset);
    return true;
}

bool MainWindow::editScheduledJob(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Регламентное задание") {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    v8::metadata::ScheduledJobInfo info;
    std::u16string failure;
    if (!v8::metadata::readScheduledJob(database, object.name, &info, &failure)) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Регламентное задание"),
                                 toQString(failure));
        }
        return false;
    }
    ScheduledJobForm form = scheduledJobFormOf(info);
    ScheduledJobDialog dialog(this);
    dialog.setValues(form, true, form.scheduleMode == 4);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    form = dialog.form();
    v8::metadata::ScheduledJobUpdate update;
    update.name = info.name;
    update.newName = form.name.toStdU16String();
    update.updateSynonym = true;
    update.synonym = form.synonym.toStdU16String();
    update.updateComment = true;
    update.comment = form.comment.toStdU16String();
    update.updateKey = true;
    update.key = form.key.toStdU16String();
    update.updateDescription = true;
    update.description = form.description.toStdU16String();
    update.updateMethod = true;
    update.method = form.method.toStdU16String();
    update.updateUse = true;
    update.use = form.use;
    update.updatePredefined = true;
    update.predefined = form.predefined;
    update.updateRestart = true;
    update.restartCountOnFailure = form.restartCount;
    update.restartIntervalOnFailure = form.restartInterval;
    if (form.scheduleMode != 4) {
        update.updateSchedule = true;
        update.schedule = scheduleFromForm(form);
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Регламентное задание"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::ScheduledJobResult result;
    if (!v8::metadata::updateScheduledJob(*editor, update, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Регламентное задание"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Регламентное задание «%1» сохранено").arg(toQString(result.name)));
    return true;
}

bool MainWindow::removeScheduledJob(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Регламентное задание") {
        return false;
    }
    const QString name = toQString(object.name);
    const std::u16string objectName = object.name;
    if (interactive &&
        QMessageBox::question(
            this, QStringLiteral("Удалить регламентное задание"),
            QStringLiteral("Удалить регламентное задание «%1»?").arg(name)) != QMessageBox::Yes) {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        return false;
    }
    if (!v8::metadata::removeScheduledJob(*editor, objectName, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Регламентное задание"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Регламентное задание «%1» удалено").arg(name));
    return true;
}

namespace {

/// Тип поля регистра из диалога: `Строка(20)`, `Число(10,2)`, `Дата`,
/// `Булево` или путь ссылки `Catalog.Валюты` / `Document.Заказ`.
bool parseInformationRegisterFieldType(const QString& text,
                                       v8::metadata::InformationRegisterFieldDraft* field) {
    const QString type = text.trimmed();
    if (type.startsWith(QStringLiteral("Catalog.")) ||
        type.startsWith(QStringLiteral("Document."))) {
        field->attributeKind = v8::metadata::AttributeKind::Reference;
        field->referenceName = type.toStdU16String();
        return true;
    }
    const auto qualifiers = [&](int* first, int* second) {
        const int open = type.indexOf(QLatin1Char('('));
        const int close = type.indexOf(QLatin1Char(')'));
        if (open < 0 || close <= open) {
            return;
        }
        const QStringList parts =
            type.mid(open + 1, close - open - 1).split(QLatin1Char(','));
        if (!parts.isEmpty()) {
            *first = parts[0].trimmed().toInt();
        }
        if (second != nullptr && parts.size() > 1) {
            *second = parts[1].trimmed().toInt();
        }
    };
    if (type.startsWith(QStringLiteral("Строка"))) {
        field->attributeKind = v8::metadata::AttributeKind::String;
        int length = field->length;
        qualifiers(&length, nullptr);
        if (length > 0) {
            field->length = static_cast<std::uint32_t>(length);
        }
        return true;
    }
    if (type.startsWith(QStringLiteral("Число"))) {
        field->attributeKind = v8::metadata::AttributeKind::Number;
        int digits = static_cast<int>(field->digits);
        int fraction = static_cast<int>(field->fraction);
        qualifiers(&digits, &fraction);
        field->digits = static_cast<std::uint32_t>(digits);
        field->fraction = static_cast<std::uint32_t>(fraction);
        return true;
    }
    if (type == QStringLiteral("Дата")) {
        field->attributeKind = v8::metadata::AttributeKind::Date;
        return true;
    }
    if (type == QStringLiteral("Булево")) {
        field->attributeKind = v8::metadata::AttributeKind::Boolean;
        return true;
    }
    return false;
}

} // namespace

bool MainWindow::addObjectKindFromTree(const std::u16string& kindId) {
    if (cfReader_ == nullptr) {
        return false;
    }
    const v8::metadata::ObjectKindInfo* kind = v8::metadata::findObjectKind(kindId);
    if (kind == nullptr) {
        return false;
    }
    if (kind->id == u"InformationRegister") {
        InformationRegisterDialog dialog(this);
        if (dialog.exec() != QDialog::Accepted) {
            return false;
        }
        const InformationRegisterForm form = dialog.form();
        if (form.name.trimmed().isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("Регистр сведений"),
                                 QStringLiteral("Укажите имя регистра"));
            return false;
        }
        v8::metadata::ObjectDraft draft;
        draft.kind = kind->id;
        draft.name = form.name.toStdU16String();
        draft.synonym = form.synonym.toStdU16String();
        draft.comment = form.comment.toStdU16String();
        const std::pair<QString, const char16_t*> periodicities[] = {
            {QStringLiteral("Nonperiodical"), u"0"},
            {QStringLiteral("Day"), u"4"},
            {QStringLiteral("Month"), u"5"},
            {QStringLiteral("Quarter"), u"6"},
            {QStringLiteral("Year"), u"7"},
        };
        std::u16string periodicity = u"0";
        for (const auto& [name, number] : periodicities) {
            if (name == form.periodicity) {
                periodicity = number;
            }
        }
        draft.properties.emplace_back(u"PERIODICITY", periodicity);
        draft.properties.emplace_back(u"STANDARDCOMMANDS", u"1");
        draft.properties.emplace_back(u"MAINFILTER", periodicity == u"0" ? u"0" : u"1");
        for (const InformationRegisterFieldForm& item : form.fields) {
            if (item.name.trimmed().isEmpty()) {
                QMessageBox::warning(this, QStringLiteral("Регистр сведений"),
                                     QStringLiteral("У каждого поля должно быть имя"));
                return false;
            }
            v8::metadata::InformationRegisterFieldDraft field;
            field.kind = item.kind == QStringLiteral("Resource")
                             ? v8::metadata::InformationRegisterFieldKind::Resource
                             : v8::metadata::InformationRegisterFieldKind::Dimension;
            field.name = item.name.toStdU16String();
            if (!parseInformationRegisterFieldType(item.type, &field)) {
                QMessageBox::warning(
                    this, QStringLiteral("Регистр сведений"),
                    QStringLiteral("Неизвестный тип поля «%1»: Строка(20), Число(10,2), Дата, "
                                   "Булево или Catalog.Имя / Document.Имя")
                        .arg(item.type));
                return false;
            }
            draft.fields.push_back(std::move(field));
        }
        if (draft.fields.empty()) {
            QMessageBox::warning(this, QStringLiteral("Регистр сведений"),
                                 QStringLiteral("Платформа не принимает регистр без измерений и "
                                                "ресурсов: добавьте хотя бы одно поле"));
            return false;
        }
        bool hasDimension = false;
        for (const v8::metadata::InformationRegisterFieldDraft& field : draft.fields) {
            if (field.kind == v8::metadata::InformationRegisterFieldKind::Dimension) {
                hasDimension = true;
            }
        }
        if (!hasDimension) {
            QMessageBox::warning(this, QStringLiteral("Регистр сведений"),
                                 QStringLiteral("Платформа не принимает регистр без измерений: "
                                                "добавьте хотя бы одно измерение"));
            return false;
        }
        return createObjectKind(draft);
    }
    if (kind->id == u"AccumulationRegister") {
        // Документы конфигурации — кандидаты в регистраторы: платформа не
        // принимает регистр накопления, который не записывает ни один документ.
        QStringList documents;
        for (const v8::metadata::cf::Category& category :
             cfReader_->configuration().categories) {
            if (category.guid != u"061d872a-5787-460e-95ac-ed74ea3a3e84") {
                continue;
            }
            for (const v8::metadata::cf::Object& document : category.objects) {
                documents << toQString(document.name);
            }
        }
        AccumulationRegisterDialog dialog(this);
        dialog.setDocuments(documents);
        if (dialog.exec() != QDialog::Accepted) {
            return false;
        }
        const AccumulationRegisterForm form = dialog.form();
        if (form.name.trimmed().isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("Регистр накопления"),
                                 QStringLiteral("Укажите имя регистра"));
            return false;
        }
        if (form.recorder.trimmed().isEmpty()) {
            QMessageBox::warning(
                this, QStringLiteral("Регистр накопления"),
                QStringLiteral("Укажите документ-регистратор: платформа не принимает "
                               "регистр, движения которого не записывает ни один документ"));
            return false;
        }
        v8::metadata::ObjectDraft draft;
        draft.kind = kind->id;
        draft.name = form.name.toStdU16String();
        draft.synonym = form.synonym.toStdU16String();
        draft.comment = form.comment.toStdU16String();
        draft.recorder = form.recorder.toStdU16String();
        draft.properties.emplace_back(u"REGISTERTYPE",
                                      form.kind == QStringLiteral("Turnovers") ? u"1" : u"0");
        draft.properties.emplace_back(u"STANDARDCOMMANDS", u"1");
        draft.properties.emplace_back(u"HELP", u"1");
        bool hasResource = false;
        for (const AccumulationRegisterFieldForm& item : form.fields) {
            if (item.name.trimmed().isEmpty()) {
                QMessageBox::warning(this, QStringLiteral("Регистр накопления"),
                                     QStringLiteral("У каждого поля должно быть имя"));
                return false;
            }
            v8::metadata::AccumulationRegisterFieldDraft field;
            field.kind = item.kind == QStringLiteral("Resource")
                             ? v8::metadata::InformationRegisterFieldKind::Resource
                             : v8::metadata::InformationRegisterFieldKind::Dimension;
            if (field.kind == v8::metadata::InformationRegisterFieldKind::Resource) {
                hasResource = true;
            }
            field.name = item.name.toStdU16String();
            if (!parseInformationRegisterFieldType(item.type, &field)) {
                QMessageBox::warning(
                    this, QStringLiteral("Регистр накопления"),
                    QStringLiteral("Неизвестный тип поля «%1»: Строка(20), Число(10,2), Дата, "
                                   "Булево или Catalog.Имя / Document.Имя")
                        .arg(item.type));
                return false;
            }
            draft.fields.push_back(std::move(field));
        }
        if (!hasResource) {
            QMessageBox::warning(this, QStringLiteral("Регистр накопления"),
                                 QStringLiteral("Платформа не принимает регистр без ресурсов: "
                                                "добавьте хотя бы один ресурс"));
            return false;
        }
        return createObjectKind(draft);
    }
    if (kind->id == u"AccountingRegister") {
        // Планы счетов — ссылка описателя, документы — кандидаты в
        // регистраторы; без них платформа регистр не принимает (ADR-0121).
        QStringList charts;
        QStringList documents;
        for (const v8::metadata::cf::Category& category :
             cfReader_->configuration().categories) {
            if (category.guid == u"238e7e88-3c5f-48b2-8a3b-81ebbecb20ed") {
                for (const v8::metadata::cf::Object& plan : category.objects) {
                    charts << toQString(plan.name);
                }
            }
            if (category.guid == u"061d872a-5787-460e-95ac-ed74ea3a3e84") {
                for (const v8::metadata::cf::Object& document : category.objects) {
                    documents << toQString(document.name);
                }
            }
        }
        AccountingRegisterDialog dialog(this);
        dialog.setCharts(charts);
        dialog.setDocuments(documents);
        if (dialog.exec() != QDialog::Accepted) {
            return false;
        }
        const AccountingRegisterForm form = dialog.form();
        if (form.name.trimmed().isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("Регистр бухгалтерии"),
                                 QStringLiteral("Укажите имя регистра"));
            return false;
        }
        if (form.chart.trimmed().isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("Регистр бухгалтерии"),
                                 QStringLiteral("Укажите план счетов: платформа не принимает "
                                                "регистр бухгалтерии без плана"));
            return false;
        }
        if (form.recorder.trimmed().isEmpty()) {
            QMessageBox::warning(
                this, QStringLiteral("Регистр бухгалтерии"),
                QStringLiteral("Укажите документ-регистратор: платформа не принимает "
                               "регистр, движения которого не записывает ни один документ"));
            return false;
        }
        v8::metadata::ObjectDraft draft;
        draft.kind = kind->id;
        draft.name = form.name.toStdU16String();
        draft.synonym = form.synonym.toStdU16String();
        draft.comment = form.comment.toStdU16String();
        draft.recorder = form.recorder.toStdU16String();
        draft.properties.emplace_back(
            u"CHARTOFACCOUNTS", u"ChartOfAccounts." + form.chart.toStdU16String());
        draft.properties.emplace_back(u"CORRESPONDENCE",
                                      form.correspondence ? u"1" : u"0");
        draft.properties.emplace_back(u"TOTALSSPLITTING",
                                      form.totalsSplitting ? u"1" : u"0");
        draft.properties.emplace_back(
            u"DATALOCK", form.dataLock == QStringLiteral("Managed") ? u"1" : u"0");
        draft.properties.emplace_back(
            u"FULLTEXTSEARCH",
            form.fullTextSearch == QStringLiteral("DontUse") ? u"0" : u"1");
        draft.properties.emplace_back(
            u"PERIODADJUSTMENT",
            v8::base::fromUtf8(std::to_string(form.periodAdjustment)));
        bool hasResource = false;
        for (const AccountingRegisterFieldForm& item : form.fields) {
            if (item.name.trimmed().isEmpty()) {
                QMessageBox::warning(this, QStringLiteral("Регистр бухгалтерии"),
                                     QStringLiteral("У каждого поля должно быть имя"));
                return false;
            }
            v8::metadata::AccountingRegisterFieldDraft field;
            field.kind = item.kind == QStringLiteral("Resource")
                             ? v8::metadata::InformationRegisterFieldKind::Resource
                             : v8::metadata::InformationRegisterFieldKind::Dimension;
            field.name = item.name.toStdU16String();
            if (!parseInformationRegisterFieldType(item.type, &field)) {
                QMessageBox::warning(
                    this, QStringLiteral("Регистр бухгалтерии"),
                    QStringLiteral("Неизвестный тип поля «%1»: Строка(20), Число(10,2), Дата, "
                                   "Булево или Catalog.Имя / Document.Имя")
                        .arg(item.type));
                return false;
            }
            if (field.kind == v8::metadata::InformationRegisterFieldKind::Resource) {
                if (field.attributeKind != v8::metadata::AttributeKind::Number) {
                    QMessageBox::warning(this, QStringLiteral("Регистр бухгалтерии"),
                                         QStringLiteral("Ресурсы регистра бухгалтерии "
                                                        "числовые: поле «%1» имеет другой тип")
                                             .arg(item.name));
                    return false;
                }
                hasResource = true;
            }
            draft.fields.push_back(std::move(field));
        }
        if (!hasResource) {
            QMessageBox::warning(this, QStringLiteral("Регистр бухгалтерии"),
                                 QStringLiteral("Платформа не принимает регистр без ресурсов: "
                                                "добавьте хотя бы один ресурс"));
            return false;
        }
        return createObjectKind(draft);
    }
    ObjectDialog dialog(toQString(kind->id), this);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    const ObjectForm form = dialog.form();
    v8::metadata::ObjectDraft draft;
    draft.kind = kind->id;
    draft.name = form.name.toStdU16String();
    draft.synonym = form.synonym.toStdU16String();
    draft.comment = form.comment.toStdU16String();
    for (const QPair<QString, QString>& property : form.properties) {
        draft.properties.emplace_back(property.first.toStdU16String(),
                                      property.second.toStdU16String());
    }
    // Значения перечисления пишутся вместе с описателем (ADR-0112).
    for (const ObjectFormValue& value : form.values) {
        v8::metadata::ObjectValueInfo item;
        item.uuid = value.uuid.toStdU16String();
        item.name = value.name.toStdU16String();
        item.synonym = value.synonym.toStdU16String();
        item.comment = value.comment.toStdU16String();
        draft.values.push_back(std::move(item));
    }
    return createObjectKind(draft);
}

bool MainWindow::createObjectKind(const v8::metadata::ObjectDraft& draft) {
    if (cfReader_ == nullptr) {
        return false;
    }
    const v8::metadata::ObjectKindInfo* kind = v8::metadata::findObjectKind(draft.kind);
    if (kind == nullptr) {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    const QString title = toQString(kind->title);
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, title, toQString(failure));
        return false;
    }
    v8::metadata::ObjectResult result;
    if (!v8::metadata::addObject(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, title, toQString(failure));
        return false;
    }
    // Новый общий макет получает пустой табличный документ: без тела
    // конфигуратор показывает «элемент пуст», а платформа ждёт MXL у макета
    // табличного документа (P6).  Такое же тело пишет сама 1С.
    if (kind->id == u"CommonTemplate") {
        auto type = std::find_if(draft.properties.begin(), draft.properties.end(),
                                 [](const auto& item) { return item.first == u"TYPE"; });
        const bool spreadsheet =
            type == draft.properties.end() || type->second.empty() || type->second == u"0" ||
            v8::base::equalsIgnoreCase(type->second, u"SpreadsheetDocument");
        if (spreadsheet) {
            v8::mxl::EditSession session;
            std::vector<std::uint8_t> empty;
            std::u16string creationError;
            if (v8::mxl::EditSession::createEmpty(0, 0, &session, &creationError) &&
                session.toBytes(&empty, &creationError)) {
                if (!v8::metadata::writeObjectPayloadBytes(*editor, u"CommonTemplate",
                                                           result.name, u"0", empty, nullptr,
                                                           &failure)) {
                    editor->discard();
                    reloadConfigurationSilently();
                    QMessageBox::warning(this, title, toQString(failure));
                    return false;
                }
            }
        }
    }
    if (!editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, title, toQString(failure));
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Создан объект: %1 «%2»").arg(title, toQString(result.name)));
    appendConfigurationBootstrapOutput(result.configurationCreated, result.cachesReset);
    return true;
}

void MainWindow::addObjectTemplateFromTree(int categoryIndex, int objectIndex) {
    if (cfReader_ == nullptr) {
        return;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (!v8::metadata::isTemplateOwnerKind(object.typeTitle)) {
        return;
    }
    if (isExternalConfiguration(configuration)) {
        addExternalTemplateFromTree(categoryIndex, objectIndex);
        return;
    }
    TemplateDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const TemplateForm form = dialog.form();
    if (form.name.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Новый макет"),
                             QStringLiteral("Укажите имя макета"));
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        QMessageBox::warning(
            this, QStringLiteral("Новый макет"),
            QStringLiteral("Макеты пишутся только в файловую базу 1CD: выгрузка .cf "
                           "не поддерживается."));
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Новый макет"), toQString(failure));
        return;
    }
    v8::metadata::ObjectTemplateDraft draft;
    draft.owner.kind = object.typeTitle;
    draft.owner.name = object.name;
    draft.name = form.name.toStdU16String();
    draft.synonym = form.synonym.toStdU16String();
    draft.comment = form.comment.toStdU16String();
    draft.type = form.type.toStdU16String();
    v8::metadata::ObjectResult result;
    std::vector<std::uint8_t> body;
    bool written = v8::metadata::addObjectTemplate(*editor, draft, &result, &failure);
    const bool spreadsheet = form.type == QStringLiteral("SpreadsheetDocument");
    if (written && spreadsheet) {
        // Пустое тело платформы (0 строк): макет сразу годится для правки, и
        // платформа видит в нём табличный документ, а не пустой элемент.
        v8::mxl::EditSession session;
        std::u16string creationError;
        written = v8::mxl::EditSession::createEmpty(0, 0, &session, &creationError) &&
                  session.toBytes(&body, &creationError) &&
                  v8::metadata::writeObjectTemplatePayload(*editor, draft.owner.kind,
                                                           draft.owner.name, draft.name, body,
                                                           nullptr, &failure);
        if (!written) {
            failure = creationError;
        }
    }
    if (written) {
        written = editor->save(&failure);
    }
    if (!written) {
        editor->discard();
    }
    editor.reset();
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        QMessageBox::warning(this, QStringLiteral("Новый макет"), toQString(failure));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    appendOutput(QStringLiteral("Создан макет %1.%2 «%3» (%4).")
                     .arg(toQString(object.typeTitle), toQString(object.name),
                          toQString(result.name), form.type));
    if (!spreadsheet) {
        statusBar()->showMessage(
            QStringLiteral("Макет «%1» создан: тело типа %2 правится вне конфигуратора")
                .arg(toQString(result.name), form.type),
            6000);
        return;
    }
    BaseTemplateRef ref;
    ref.kind = object.typeTitle;
    ref.ownerName = object.name;
    ref.name = result.name;
    const QString title = toQString(result.name);
    const QString elementName = toQString(v8::metadata::cf::referencePayloadName(result.uuid));
    openTemplateTab(title, elementName, body, ref);
}

void MainWindow::deleteObjectTemplateFromTree(const QString& kind, const QString& objectName,
                                              const QString& templateName) {
    if (cfReader_ != nullptr && isExternalConfiguration(cfReader_->configuration())) {
        if (QMessageBox::question(
                this, QStringLiteral("Удалить макет"),
                QStringLiteral("Удалить макет «%1» у объекта «%2» из файла .epf/.erf?")
                    .arg(templateName, objectName)) != QMessageBox::Yes) {
            return;
        }
        const std::filesystem::path path(cfPath_.toStdU16String());
        cfReader_.reset();
        std::u16string failure;
        const bool removed = v8::metadata::cf::removeExternalTemplate(
            path, templateName.toStdU16String(), &failure);
        reloadConfigurationSilently();
        if (!removed) {
            appendOutput(toQString(failure));
            QMessageBox::warning(this, QStringLiteral("Удалить макет"), toQString(failure));
            return;
        }
        appendOutput(
            QStringLiteral("Макет «%1» удалён у объекта «%2»").arg(templateName, objectName));
        statusBar()->showMessage(QStringLiteral("Макет удалён из файла"));
        return;
    }
    if (QMessageBox::question(
            this, QStringLiteral("Удалить макет"),
            QStringLiteral("Удалить макет «%1» у объекта «%2»?\n\n"
                           "Описатель макета, его тело и записи в версиях будут удалены из "
                           "базы; рядом останется резервная копия файла базы.")
                .arg(templateName, objectName)) != QMessageBox::Yes) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        QMessageBox::warning(this, QStringLiteral("Удалить макет"),
                             QStringLiteral("Макеты правятся только в файловой базе 1CD."));
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить макет"), toQString(failure));
        return;
    }
    v8::metadata::ObjectResult result;
    if (!v8::metadata::removeObjectTemplate(*editor, kind.toStdU16String(),
                                            objectName.toStdU16String(),
                                            templateName.toStdU16String(), &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить макет"), toQString(failure));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Макет «%1» удалён у объекта «%2»").arg(templateName, objectName));
}

bool MainWindow::addObjectKindByName(const QString& kind, const QString& name) {
    const v8::metadata::ObjectKindInfo* info =
        v8::metadata::findObjectKind(kind.toStdU16String());
    if (info == nullptr) {
        return false;
    }
    v8::metadata::ObjectDraft draft;
    draft.kind = info->id;
    draft.name = name.toStdU16String();
    return createObjectKind(draft);
}

bool MainWindow::addInformationRegisterByName(const QString& name, const QString& dimension,
                                              const QString& resource) {
    v8::metadata::ObjectDraft draft;
    draft.kind = u"InformationRegister";
    draft.name = name.toStdU16String();
    draft.properties.emplace_back(u"PERIODICITY", u"0");
    draft.properties.emplace_back(u"STANDARDCOMMANDS", u"1");
    draft.properties.emplace_back(u"MAINFILTER", u"0");
    const std::pair<QString, bool> specs[] = {{dimension, false}, {resource, true}};
    for (const auto& [spec, resourceField] : specs) {
        if (spec.trimmed().isEmpty()) {
            continue;
        }
        const int colon = spec.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            appendOutput(QStringLiteral("Поле задаётся как имя:тип"));
            return false;
        }
        v8::metadata::InformationRegisterFieldDraft field;
        field.kind = resourceField
                         ? v8::metadata::InformationRegisterFieldKind::Resource
                         : v8::metadata::InformationRegisterFieldKind::Dimension;
        field.name = spec.left(colon).toStdU16String();
        if (!parseInformationRegisterFieldType(spec.mid(colon + 1), &field)) {
            appendOutput(QStringLiteral("Неизвестный тип поля: ") + spec.mid(colon + 1));
            return false;
        }
        draft.fields.push_back(std::move(field));
    }
    return createObjectKind(draft);
}

bool MainWindow::addAccumulationRegisterByName(const QString& name, const QString& recorder,
                                               const QString& resource) {
    v8::metadata::ObjectDraft draft;
    draft.kind = u"AccumulationRegister";
    draft.name = name.toStdU16String();
    draft.recorder = recorder.toStdU16String();
    draft.properties.emplace_back(u"REGISTERTYPE", u"0");
    draft.properties.emplace_back(u"STANDARDCOMMANDS", u"1");
    draft.properties.emplace_back(u"HELP", u"1");
    const int colon = resource.indexOf(QLatin1Char(':'));
    if (colon <= 0) {
        appendOutput(QStringLiteral("Поле задаётся как имя:тип"));
        return false;
    }
    v8::metadata::AccumulationRegisterFieldDraft field;
    field.kind = v8::metadata::InformationRegisterFieldKind::Resource;
    field.name = resource.left(colon).toStdU16String();
    if (!parseInformationRegisterFieldType(resource.mid(colon + 1), &field)) {
        appendOutput(QStringLiteral("Неизвестный тип поля: ") + resource.mid(colon + 1));
        return false;
    }
    draft.fields.push_back(std::move(field));
    return createObjectKind(draft);
}

bool MainWindow::addAccountingRegisterByName(const QString& name, const QString& chart,
                                             const QString& recorder, const QString& dimension,
                                             const QString& resource) {
    v8::metadata::ObjectDraft draft;
    draft.kind = u"AccountingRegister";
    draft.name = name.toStdU16String();
    draft.recorder = recorder.toStdU16String();
    draft.properties.emplace_back(u"CHARTOFACCOUNTS",
                                  u"ChartOfAccounts." + chart.toStdU16String());
    draft.properties.emplace_back(u"CORRESPONDENCE", u"0");
    draft.properties.emplace_back(u"TOTALSSPLITTING", u"0");
    draft.properties.emplace_back(u"DATALOCK", u"0");
    draft.properties.emplace_back(u"FULLTEXTSEARCH", u"1");
    draft.properties.emplace_back(u"PERIODADJUSTMENT", u"1");
    const auto addField = [&](const QString& spec, bool resourceField) {
        const int colon = spec.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            appendOutput(QStringLiteral("Поле задаётся как имя:тип"));
            return false;
        }
        v8::metadata::AccountingRegisterFieldDraft field;
        field.kind = resourceField ? v8::metadata::InformationRegisterFieldKind::Resource
                                   : v8::metadata::InformationRegisterFieldKind::Dimension;
        field.name = spec.left(colon).toStdU16String();
        if (!parseInformationRegisterFieldType(spec.mid(colon + 1), &field)) {
            appendOutput(QStringLiteral("Неизвестный тип поля: ") + spec.mid(colon + 1));
            return false;
        }
        if (resourceField && field.attributeKind != v8::metadata::AttributeKind::Number) {
            appendOutput(QStringLiteral("Ресурсы регистра бухгалтерии числовые"));
            return false;
        }
        draft.fields.push_back(std::move(field));
        return true;
    };
    if (!addField(dimension, false) || !addField(resource, true)) {
        return false;
    }
    return createObjectKind(draft);
}

bool MainWindow::editGenericObject(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    const v8::metadata::ObjectKindInfo* kind = v8::metadata::findObjectKind(object.typeTitle);
    if (kind == nullptr) {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    const QString title = toQString(kind->title);
    std::u16string failure;
    v8::metadata::ObjectInfo info;
    if (!v8::metadata::readObject(database, kind->id, object.name, &info, &failure)) {
        if (interactive) {
            QMessageBox::warning(this, title, toQString(failure));
        }
        return false;
    }
    ObjectForm form;
    form.name = toQString(info.name);
    form.synonym = toQString(info.synonym);
    form.comment = toQString(info.comment);
    for (const auto& [key, value] : info.properties) {
        form.properties.append({toQString(key), toQString(value)});
    }
    if (v8::metadata::objectKindHasValues(kind->id)) {
        std::vector<v8::metadata::ObjectValueInfo> values;
        if (!v8::metadata::listObjectValues(database, kind->id, info.name, &values, &failure)) {
            if (interactive) {
                QMessageBox::warning(this, title, toQString(failure));
            }
            return false;
        }
        for (const v8::metadata::ObjectValueInfo& value : values) {
            ObjectFormValue item;
            item.uuid = toQString(value.uuid);
            item.name = toQString(value.name);
            item.synonym = toQString(value.synonym);
            item.comment = toQString(value.comment);
            form.values.append(item);
        }
    }
    ObjectDialog dialog(toQString(kind->id), this);
    dialog.setValues(form);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    form = dialog.form();
    v8::metadata::ObjectUpdate update;
    update.kind = kind->id;
    update.name = info.name;
    update.newName = form.name.toStdU16String();
    update.synonym = form.synonym.toStdU16String();
    update.comment = form.comment.toStdU16String();
    for (const QPair<QString, QString>& property : form.properties) {
        update.properties.emplace_back(property.first.toStdU16String(),
                                       property.second.toStdU16String());
    }
    std::vector<v8::metadata::ObjectValueInfo> updatedValues;
    for (const ObjectFormValue& value : form.values) {
        v8::metadata::ObjectValueInfo item;
        item.uuid = value.uuid.toStdU16String();
        item.name = value.name.toStdU16String();
        item.synonym = value.synonym.toStdU16String();
        item.comment = value.comment.toStdU16String();
        updatedValues.push_back(std::move(item));
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, title, toQString(failure));
        }
        return false;
    }
    v8::metadata::ObjectResult result;
    if (!v8::metadata::updateObject(*editor, update, &result, &failure) ||
        (v8::metadata::objectKindHasValues(kind->id) &&
         !v8::metadata::writeObjectValues(*editor, kind->id, result.name, updatedValues, &result,
                                          &failure)) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, title, toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Сохранён объект: %1 «%2»").arg(title, toQString(result.name)));
    return true;
}

bool MainWindow::removeGenericObject(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    const v8::metadata::ObjectKindInfo* kind = v8::metadata::findObjectKind(object.typeTitle);
    if (kind == nullptr) {
        return false;
    }
    const QString title = toQString(kind->title);
    const QString name = toQString(object.name);
    const std::u16string objectName = object.name;
    QString removeAction = toQString(kind->removeActionTitle);
    if (removeAction.endsWith(QStringLiteral("…"))) {
        removeAction.chop(1);
    }
    if (interactive &&
        QMessageBox::question(this, removeAction,
                              QStringLiteral("%1 «%2»?").arg(removeAction, name)) !=
            QMessageBox::Yes) {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        return false;
    }
    if (!v8::metadata::removeObject(*editor, kind->id, objectName, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, title, toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Удалён объект: %1 «%2»").arg(title, name));
    return true;
}

bool MainWindow::addCommonAttributeFromTree() {
    if (cfReader_ == nullptr) {
        return false;
    }
    CommonAttributeDialog dialog(sessionCatalogNames(cfReader_->configuration()), this);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::CommonAttributeDraft draft;
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.comment = dialog.comment().toStdU16String();
    draft.kind = sessionKindFromDialog(dialog.kind());
    draft.length = static_cast<std::uint32_t>(dialog.length());
    draft.digits = static_cast<std::uint32_t>(dialog.digits());
    draft.fraction = static_cast<std::uint32_t>(dialog.fraction());
    draft.referenceName = dialog.reference().toStdU16String();
    for (const QString& item : dialog.content()) {
        draft.content.push_back(item.toStdU16String());
    }
    draft.autoUse = dialog.autoUse();
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Общий реквизит"), toQString(failure));
        return false;
    }
    v8::metadata::CommonAttributeResult result;
    if (!v8::metadata::addCommonAttribute(*editor, draft, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Общий реквизит"), toQString(failure));
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Общий реквизит «%1» создан").arg(toQString(result.name)));
    appendConfigurationBootstrapOutput(result.configurationCreated, result.cachesReset);
    return true;
}

bool MainWindow::editCommonAttribute(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Общий реквизит") {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    std::vector<v8::metadata::CommonAttributeInfo> attributes;
    std::u16string failure;
    if (!v8::metadata::listCommonAttributes(database, &attributes, &failure)) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Общий реквизит"), toQString(failure));
        }
        return false;
    }
    const auto found = std::find_if(attributes.begin(), attributes.end(), [&](const auto& item) {
        return v8::base::equalsIgnoreCase(item.uuid, object.guid);
    });
    if (found == attributes.end()) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Общий реквизит"),
                                 QStringLiteral("Общий реквизит не найден в конфигурации"));
        }
        return false;
    }
    QString reference;
    if (!found->referenceTypeUuids.empty()) {
        for (const v8::metadata::cf::Category& candidate : configuration.categories) {
            if (candidate.typeTitle != u"Справочник") {
                continue;
            }
            for (const v8::metadata::cf::Object& catalog : candidate.objects) {
                for (const std::u16string& typeId : catalog.typeIds) {
                    if (v8::base::equalsIgnoreCase(typeId, found->referenceTypeUuids.front())) {
                        reference = toQString(catalog.name);
                        break;
                    }
                }
                if (!reference.isEmpty()) {
                    break;
                }
            }
            if (!reference.isEmpty()) {
                break;
            }
        }
    }
    CommonAttributeDialog dialog(sessionCatalogNames(configuration), this);
    QStringList content;
    for (const std::u16string& item : found->contentNames) {
        content << toQString(item);
    }
    dialog.setValues(toQString(found->name), toQString(found->synonym),
                     toQString(found->comment), sessionDialogKind(found->kind),
                     static_cast<int>(found->length), static_cast<int>(found->digits),
                     static_cast<int>(found->fraction), found->autoUse, reference, content);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::CommonAttributeUpdate update;
    update.uuid = found->uuid;
    update.newName = dialog.name().toStdU16String();
    update.synonym = dialog.synonym().toStdU16String();
    update.comment = dialog.comment().toStdU16String();
    update.kind = sessionKindFromDialog(dialog.kind());
    update.length = static_cast<std::uint32_t>(dialog.length());
    update.digits = static_cast<std::uint32_t>(dialog.digits());
    update.fraction = static_cast<std::uint32_t>(dialog.fraction());
    update.referenceName = dialog.reference().toStdU16String();
    update.referenceTypeUuids = found->referenceTypeUuids;
    std::vector<std::u16string> contentItems;
    for (const QString& item : dialog.content()) {
        contentItems.push_back(item.toStdU16String());
    }
    update.content = contentItems;
    update.autoUse = dialog.autoUse();
    cfReader_.reset();
    v8::storage::WriteOptions options;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Общий реквизит"), toQString(failure));
        }
        return false;
    }
    v8::metadata::CommonAttributeResult result;
    if (!v8::metadata::updateCommonAttribute(*editor, update, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Общий реквизит"), toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Общий реквизит «%1» сохранён").arg(toQString(result.name)));
    return true;
}

bool MainWindow::removeCommonAttribute(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Общий реквизит") {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    if (interactive) {
        const QString question =
            QStringLiteral("Удалить общий реквизит «%1» из конфигурации?")
                .arg(toQString(object.name));
        if (QMessageBox::question(this, QStringLiteral("Удалить общий реквизит"), question,
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) !=
            QMessageBox::Yes) {
            return false;
        }
    }
    const std::u16string uuid = object.guid;
    const std::u16string name = object.name;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Общий реквизит"), toQString(failure));
        }
        return false;
    }
    if (!v8::metadata::removeCommonAttribute(*editor, uuid, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Общий реквизит"), toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Общий реквизит «%1» удалён").arg(toQString(name)));
    return true;
}

bool MainWindow::addExchangePlanFromTree() {
    if (cfReader_ == nullptr) {
        return false;
    }
    ExchangePlanDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::ExchangePlanDraft draft;
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.comment = dialog.comment().toStdU16String();
    draft.codeLength = static_cast<std::uint32_t>(dialog.codeLength());
    draft.descriptionLength = static_cast<std::uint32_t>(dialog.descriptionLength());
    draft.distributedInfoBase = dialog.distributedInfoBase();
    draft.includeConfigurationExtensions = dialog.includeConfigurationExtensions();
    for (const QString& item : dialog.content()) {
        v8::metadata::ExchangePlanContentItem content;
        content.metadata = item.toStdU16String();
        draft.content.push_back(std::move(content));
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("План обмена"), toQString(failure));
        return false;
    }
    v8::metadata::ExchangePlanResult result;
    if (!v8::metadata::addExchangePlan(*editor, draft, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("План обмена"), toQString(failure));
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("План обмена «%1» создан").arg(toQString(result.name)));
    appendConfigurationBootstrapOutput(result.configurationCreated, result.cachesReset);
    return true;
}

bool MainWindow::editExchangePlan(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"План обмена") {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    std::vector<v8::metadata::ExchangePlanInfo> plans;
    std::u16string failure;
    if (!v8::metadata::listExchangePlans(database, &plans, &failure)) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("План обмена"), toQString(failure));
        }
        return false;
    }
    const auto found = std::find_if(plans.begin(), plans.end(), [&](const auto& item) {
        return v8::base::equalsIgnoreCase(item.uuid, object.guid);
    });
    if (found == plans.end()) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("План обмена"),
                                 QStringLiteral("План обмена не найден в конфигурации"));
        }
        return false;
    }
    ExchangePlanDialog dialog(this);
    QStringList content;
    for (const auto& item : found->content) {
        QString text = toQString(item.metadata);
        if (item.autoRecord) {
            text += QStringLiteral(": allow");
        }
        content << text;
    }
    dialog.setValues(toQString(found->name), toQString(found->synonym),
                     toQString(found->comment), static_cast<int>(found->codeLength),
                     static_cast<int>(found->descriptionLength), found->distributedInfoBase,
                     found->includeConfigurationExtensions, content);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::ExchangePlanUpdate update;
    update.uuid = found->uuid;
    update.name = dialog.name().toStdU16String();
    update.synonym = dialog.synonym().toStdU16String();
    update.comment = dialog.comment().toStdU16String();
    update.codeLength = static_cast<std::uint32_t>(dialog.codeLength());
    update.descriptionLength = static_cast<std::uint32_t>(dialog.descriptionLength());
    update.distributedInfoBase = dialog.distributedInfoBase();
    update.includeConfigurationExtensions = dialog.includeConfigurationExtensions();
    update.content.emplace();
    for (const QString& item : dialog.content()) {
        v8::metadata::ExchangePlanContentItem contentItem;
        contentItem.metadata = item.toStdU16String();
        update.content->push_back(std::move(contentItem));
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("План обмена"), toQString(failure));
        }
        return false;
    }
    v8::metadata::ExchangePlanResult result;
    if (!v8::metadata::updateExchangePlan(*editor, update, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("План обмена"), toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("План обмена «%1» сохранён").arg(toQString(result.name)));
    return true;
}

bool MainWindow::removeExchangePlan(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"План обмена") {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    if (interactive) {
        const QString question =
            QStringLiteral("Удалить план обмена «%1» из конфигурации?")
                .arg(toQString(object.name));
        if (QMessageBox::question(this, QStringLiteral("Удалить план обмена"), question,
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) !=
            QMessageBox::Yes) {
            return false;
        }
    }
    const std::u16string uuid = object.guid;
    const std::u16string name = object.name;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("План обмена"), toQString(failure));
        }
        return false;
    }
    if (!v8::metadata::removeExchangePlan(*editor, uuid, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("План обмена"), toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("План обмена «%1» удалён").arg(toQString(name)));
    return true;
}

namespace {
QStringList catalogTargets(const v8::metadata::cf::Configuration& configuration);
bool parseTypeText(const QString& text, v8::metadata::AttributeKind* kind, int* length, int* digits,
                   int* fraction);
}  // namespace

bool MainWindow::addExchangePlanAttribute(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"План обмена") {
        return false;
    }
    CatalogAttributeDialog dialog(this);
    dialog.setReferenceTargets(catalogTargets(configuration));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::ExchangePlanAttributeDraft draft;
    draft.plan = object.name;
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.comment = dialog.comment().toStdU16String();
    draft.kind = dialog.kind();
    draft.length = static_cast<std::uint32_t>(dialog.length());
    draft.digits = static_cast<std::uint32_t>(dialog.digits());
    draft.fraction = static_cast<std::uint32_t>(dialog.fraction());
    if (dialog.kind() == v8::metadata::AttributeKind::Reference) {
        draft.referenceName = dialog.referenceName().toStdU16String();
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит плана"), toQString(failure));
        }
        return false;
    }
    v8::metadata::AttributeResult result;
    if (!v8::metadata::addExchangePlanAttribute(*editor, draft, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит плана"), toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Реквизит плана «%1» (%2) записан и применён без платформы 1С.")
                     .arg(toQString(result.name), toQString(result.typeText)));
    return true;
}

bool MainWindow::editExchangePlanAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                           bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"План обмена") {
        return false;
    }
    const v8::metadata::cf::Section* attributes =
        object.section(v8::metadata::cf::SectionKind::Attributes);
    if (attributes == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(attributes->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = attributes->entries[entryIndex];
    v8::metadata::AttributeKind kind = v8::metadata::AttributeKind::String;
    int length = 20;
    int digits = 10;
    int fraction = 2;
    if (!parseTypeText(toQString(entry.typeText), &kind, &length, &digits, &fraction)) {
        QMessageBox::warning(this, QStringLiteral("Реквизит плана"),
                             QStringLiteral("Тип реквизита «%1» не поддерживается правкой.")
                                 .arg(toQString(entry.typeText)));
        return false;
    }
    CatalogAttributeDialog dialog(this);
    dialog.setReferenceTargets(catalogTargets(configuration));
    const QString existingReference =
        kind == v8::metadata::AttributeKind::Reference
            ? toQString(entry.typeText).section(QLatin1Char('.'), 1, 1)
            : QString();
    dialog.setExisting(toQString(entry.name), kind, length, digits, fraction,
                       toQString(entry.synonym), toQString(entry.comment), existingReference);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::ExchangePlanAttributeUpdate update;
    update.plan = object.name;
    update.name = entry.name;
    if (dialog.name().toStdU16String() != entry.name) {
        update.newName = dialog.name().toStdU16String();
    }
    if (dialog.synonym().toStdU16String() != entry.synonym) {
        update.synonym = dialog.synonym().toStdU16String();
    }
    if (dialog.comment().toStdU16String() != entry.comment) {
        update.comment = dialog.comment().toStdU16String();
    }
    if (dialog.kind() != kind || dialog.length() != length || dialog.digits() != digits ||
        dialog.fraction() != fraction ||
        (dialog.kind() == v8::metadata::AttributeKind::Reference &&
         dialog.referenceName() != existingReference)) {
        update.kind = dialog.kind();
        update.length = static_cast<std::uint32_t>(dialog.length());
        update.digits = static_cast<std::uint32_t>(dialog.digits());
        update.fraction = static_cast<std::uint32_t>(dialog.fraction());
        if (dialog.kind() == v8::metadata::AttributeKind::Reference) {
            update.referenceName = dialog.referenceName().toStdU16String();
        }
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит плана"), toQString(failure));
        }
        return false;
    }
    v8::metadata::AttributeResult result;
    if (!v8::metadata::updateExchangePlanAttribute(*editor, update, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит плана"), toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Реквизит плана «%1» сохранён.").arg(toQString(result.name)));
    return true;
}

bool MainWindow::removeExchangePlanAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                             bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"План обмена") {
        return false;
    }
    const v8::metadata::cf::Section* attributes =
        object.section(v8::metadata::cf::SectionKind::Attributes);
    if (attributes == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(attributes->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = attributes->entries[entryIndex];
    if (interactive) {
        const QString question =
            QStringLiteral("Удалить реквизит «%1» из плана обмена?")
                .arg(toQString(entry.name));
        if (QMessageBox::question(this, QStringLiteral("Удалить реквизит плана"), question,
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) !=
            QMessageBox::Yes) {
            return false;
        }
    }
    const std::u16string plan = object.name;
    const std::u16string name = entry.name;
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит плана"), toQString(failure));
        }
        return false;
    }
    if (!v8::metadata::removeExchangePlanAttribute(*editor, plan, name, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит плана"), toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Реквизит плана «%1» удалён.").arg(toQString(name)));
    return true;
}

bool MainWindow::addExchangePlanTabularSection(int categoryIndex, int objectIndex,
                                               bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"План обмена") {
        return false;
    }
    bool accepted = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Новая табличная часть"), QStringLiteral("Имя:"),
        QLineEdit::Normal, QString(), &accepted).trimmed();
    if (!accepted || name.isEmpty()) {
        return false;
    }
    const std::u16string planName = object.name;
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Табличная часть"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::ExchangePlanTabularSectionDraft draft;
    draft.plan = planName;
    draft.name = name.toStdU16String();
    draft.synonym = draft.name;
    v8::metadata::ExchangePlanTabularSectionInfo result;
    if (!v8::metadata::addExchangePlanTabularSection(*editor, draft, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Табличная часть"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Табличная часть «%1» добавлена в план обмена «%2» "
                                "и применена без платформы")
                     .arg(name, toQString(planName)));
    return true;
}

bool MainWindow::addExchangePlanTabularAttribute(int categoryIndex, int objectIndex,
                                                 int sectionIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"План обмена") {
        return false;
    }
    const v8::metadata::cf::Section* sections =
        object.section(v8::metadata::cf::SectionKind::TabularSections);
    if (sections == nullptr || sectionIndex < 0 ||
        sectionIndex >= static_cast<int>(sections->entries.size())) {
        return false;
    }
    const QString sectionName = toQString(sections->entries[sectionIndex].name);
    CatalogAttributeDialog dialog(this);
    dialog.setReferenceTargets(catalogTargets(configuration));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::CatalogAttributeDraft draft;
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.comment = dialog.comment().toStdU16String();
    draft.kind = dialog.kind();
    draft.length = static_cast<std::uint32_t>(dialog.length());
    draft.digits = static_cast<std::uint32_t>(dialog.digits());
    draft.fraction = static_cast<std::uint32_t>(dialog.fraction());
    if (dialog.kind() == v8::metadata::AttributeKind::Reference) {
        draft.referenceName = dialog.referenceName().toStdU16String();
    }
    const std::u16string planName = object.name;
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит табличной части"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::AttributeResult result;
    if (!v8::metadata::addExchangePlanTabularAttribute(
            *editor, planName, sectionName.toStdU16String(), draft, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит табличной части"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Реквизит ТЧ «%1» добавлен в «%2» и применён без платформы")
                     .arg(toQString(result.name), sectionName));
    return true;
}

bool MainWindow::removeExchangePlanTabularSection(int categoryIndex, int objectIndex,
                                                  int sectionIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"План обмена") {
        return false;
    }
    const v8::metadata::cf::Section* sections =
        object.section(v8::metadata::cf::SectionKind::TabularSections);
    if (sections == nullptr || sectionIndex < 0 ||
        sectionIndex >= static_cast<int>(sections->entries.size())) {
        return false;
    }
    const QString sectionName = toQString(sections->entries[sectionIndex].name);
    if (interactive &&
        QMessageBox::question(this, QStringLiteral("Удалить табличную часть"),
                              QStringLiteral("Удалить «%1»?").arg(sectionName)) !=
            QMessageBox::Yes) {
        return false;
    }
    const std::u16string planName = object.name;
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        return false;
    }
    if (!v8::metadata::removeExchangePlanTabularSection(
            *editor, planName, sectionName.toStdU16String(), &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Табличная часть"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Табличная часть «%1» удалена").arg(sectionName));
    return true;
}

bool MainWindow::removeExchangePlanTabularAttribute(int categoryIndex, int objectIndex,
                                                    int sectionIndex, int entryIndex,
                                                    bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"План обмена") {
        return false;
    }
    const v8::metadata::cf::Section* sections =
        object.section(v8::metadata::cf::SectionKind::TabularSections);
    if (sections == nullptr || sectionIndex < 0 ||
        sectionIndex >= static_cast<int>(sections->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Section& section = *sections;
    const v8::metadata::cf::Entry& entry = sections->entries[sectionIndex];
    if (entryIndex < 0 || entryIndex >= static_cast<int>(entry.children.size())) {
        return false;
    }
    const QString sectionName = toQString(entry.name);
    const QString attributeName = toQString(entry.children[entryIndex].name);
    (void)section;
    if (interactive &&
        QMessageBox::question(this, QStringLiteral("Удалить реквизит ТЧ"),
                              QStringLiteral("Удалить «%1»?").arg(attributeName)) !=
            QMessageBox::Yes) {
        return false;
    }
    const std::u16string planName = object.name;
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        return false;
    }
    if (!v8::metadata::removeExchangePlanTabularAttribute(
            *editor, planName, sectionName.toStdU16String(), attributeName.toStdU16String(),
            &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Реквизит ТЧ «%1» удалён").arg(attributeName));
    return true;
}

bool MainWindow::addExchangePlanCommand(int categoryIndex, int objectIndex,
                                        bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"План обмена") {
        return false;
    }
    bool accepted = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Новая команда"), QStringLiteral("Имя команды:"),
        QLineEdit::Normal, QString(), &accepted).trimmed();
    if (!accepted || name.isEmpty()) {
        return false;
    }
    const QString synonym = QInputDialog::getText(
        this, QStringLiteral("Новая команда"), QStringLiteral("Синоним:"),
        QLineEdit::Normal, name, &accepted).trimmed();
    if (!accepted) {
        return false;
    }
    const QString comment = QInputDialog::getText(
        this, QStringLiteral("Новая команда"), QStringLiteral("Комментарий:"),
        QLineEdit::Normal, QString(), &accepted).trimmed();
    if (!accepted) {
        return false;
    }
    const std::u16string planName = object.name;
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Команда"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::ExchangePlanCommandDraft draft;
    draft.plan = planName;
    draft.name = name.toStdU16String();
    draft.synonym = synonym.toStdU16String();
    draft.comment = comment.toStdU16String();
    std::u16string uuid;
    if (!v8::metadata::addExchangePlanCommand(*editor, draft, &uuid, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Команда"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Команда плана «%1» создана и применена без платформы")
                     .arg(name));
    return true;
}

bool MainWindow::editExchangePlanCommand(int categoryIndex, int objectIndex,
                                         int entryIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"План обмена") {
        return false;
    }
    const v8::metadata::cf::Section* commands =
        object.section(v8::metadata::cf::SectionKind::Commands);
    if (commands == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(commands->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = commands->entries[entryIndex];
    const QString oldName = toQString(entry.name);
    bool accepted = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Свойства команды"), QStringLiteral("Новое имя:"),
        QLineEdit::Normal, oldName, &accepted).trimmed();
    if (!accepted || name.isEmpty()) {
        return false;
    }
    QString synonym = toQString(entry.synonym);
    if (!accepted) {
        return false;
    }
    synonym = QInputDialog::getText(
        this, QStringLiteral("Свойства команды"), QStringLiteral("Синоним:"),
        QLineEdit::Normal, synonym, &accepted).trimmed();
    if (!accepted) {
        return false;
    }
    const QString comment = QInputDialog::getText(
        this, QStringLiteral("Свойства команды"), QStringLiteral("Комментарий:"),
        QLineEdit::Normal, toQString(entry.comment), &accepted).trimmed();
    if (!accepted) {
        return false;
    }
    const std::u16string planName = object.name;
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        return false;
    }
    v8::metadata::ExchangePlanCommandUpdate update;
    update.plan = planName;
    update.name = entry.name;
    update.newName = name.toStdU16String();
    update.synonym = synonym.toStdU16String();
    update.comment = comment.toStdU16String();
    if (!v8::metadata::updateExchangePlanCommand(*editor, update, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Команда"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Команда плана «%1» сохранена").arg(name));
    return true;
}

bool MainWindow::removeExchangePlanCommand(int categoryIndex, int objectIndex,
                                           int entryIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"План обмена") {
        return false;
    }
    const v8::metadata::cf::Section* commands =
        object.section(v8::metadata::cf::SectionKind::Commands);
    if (commands == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(commands->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = commands->entries[entryIndex];
    const QString name = toQString(entry.name);
    if (interactive &&
        QMessageBox::question(this, QStringLiteral("Удалить команду"),
                              QStringLiteral("Удалить команду «%1»?").arg(name)) !=
            QMessageBox::Yes) {
        return false;
    }
    const std::u16string planName = object.name;
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        return false;
    }
    if (!v8::metadata::removeExchangePlanCommand(*editor, planName, entry.name, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Команда"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Команда плана «%1» удалена").arg(name));
    return true;
}

bool MainWindow::addSessionParameterByName(const QString& name, const QString& typeSpec) {
    v8::metadata::SessionParameterDraft draft;
    draft.name = name.toStdU16String();
    const QString type = typeSpec.trimmed();
    if (type.startsWith(QStringLiteral("ref:"))) {
        draft.kind = v8::metadata::AttributeKind::Reference;
        draft.referenceName = type.mid(4).toStdU16String();
    } else if (type == QStringLiteral("date")) {
        draft.kind = v8::metadata::AttributeKind::Date;
    } else if (type == QStringLiteral("bool")) {
        draft.kind = v8::metadata::AttributeKind::Boolean;
    } else if (type.startsWith(QStringLiteral("number"))) {
        draft.kind = v8::metadata::AttributeKind::Number;
        const int colon = type.indexOf(QLatin1Char(':'));
        if (colon >= 0) {
            const QStringList parts = type.mid(colon + 1).split(QLatin1Char('.'));
            if (!parts.isEmpty()) {
                draft.digits = static_cast<std::uint32_t>(parts[0].toUInt());
            }
            if (parts.size() > 1) {
                draft.fraction = static_cast<std::uint32_t>(parts[1].toUInt());
            }
        }
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    v8::metadata::SessionParameterResult result;
    if (!v8::metadata::addSessionParameter(*editor, draft, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Параметр сеанса «%1» создан").arg(toQString(result.name)));
    appendConfigurationBootstrapOutput(result.configurationCreated, result.cachesReset);
    return true;
}

bool MainWindow::addCommonModuleByName(const QString& name) {
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    v8::metadata::CommonModuleDraft draft;
    draft.name = name.toStdU16String();
    draft.synonym = draft.name;
    v8::metadata::CommonModuleResult result;
    if (!v8::metadata::addCommonModule(*editor, draft, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Общий модуль «%1» создан: файл модуля %2")
                     .arg(toQString(result.name), toQString(result.moduleElement)));
    appendConfigurationBootstrapOutput(result.configurationCreated, result.cachesReset);
    return true;
}

bool MainWindow::removeCommonModule(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Общий модуль") {
        return false;
    }
    const QString name = toQString(object.name);
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    if (interactive) {
        QMessageBox box(QMessageBox::Question, QStringLiteral("Удалить общий модуль"),
                        QStringLiteral("Удалить общий модуль «%1» вместе с его модулем?").arg(name),
                        QMessageBox::Yes | QMessageBox::No, this);
        box.button(QMessageBox::Yes)->setText(QStringLiteral("Удалить"));
        box.button(QMessageBox::No)->setText(QStringLiteral("Отмена"));
        if (box.exec() != QMessageBox::Yes) {
            return false;
        }
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Общий модуль"), toQString(failure));
        }
        return false;
    }
    if (!v8::metadata::removeCommonModule(*editor, object.name, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Общий модуль"), toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    closeModuleTabs();
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Общий модуль «%1» удалён").arg(name));
    return true;
}

bool MainWindow::editCommonModule(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Общий модуль") {
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    v8::metadata::CommonModuleDraft properties;
    std::u16string failure;
    if (!v8::metadata::readCommonModuleProperties(database, object.name, &properties, &failure)) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Общий модуль"), toQString(failure));
        }
        return false;
    }
    CommonModuleDialog dialog(this);
    dialog.setValues(toQString(properties.name), toQString(properties.synonym),
                     toQString(properties.comment), properties.flags.global,
                     properties.flags.clientManaged, properties.flags.server,
                     properties.flags.externalConnection, properties.flags.clientOrdinary,
                     properties.flags.serverCall, properties.flags.privileged,
                     static_cast<int>(properties.flags.returnValuesReuse));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::CommonModuleUpdate update;
    update.name = object.name;
    update.newName = dialog.name().toStdU16String();
    update.synonym = dialog.synonym().toStdU16String();
    update.comment = dialog.comment().toStdU16String();
    v8::metadata::CommonModuleFlags flags;
    flags.clientOrdinary = dialog.clientOrdinary();
    flags.server = dialog.server();
    flags.externalConnection = dialog.external();
    flags.privileged = dialog.privileged();
    flags.global = dialog.global();
    flags.clientManaged = dialog.clientManaged();
    flags.returnValuesReuse = static_cast<std::uint32_t>(dialog.returnValuesReuse());
    flags.serverCall = dialog.serverCall();
    update.flags = flags;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Общий модуль"), toQString(failure));
        }
        return false;
    }
    v8::metadata::CommonModuleDraft updated;
    if (!v8::metadata::updateCommonModuleProperties(*editor, update, &updated, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Общий модуль"), toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    if (toQString(properties.name) != toQString(updated.name)) {
        closeModuleTabs();
    }
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Свойства общего модуля «%1» сохранены").arg(toQString(updated.name)));
    return true;
}

void MainWindow::addCommonModuleFromTree() {
    if (cfReader_ == nullptr) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        QMessageBox::information(
            this, QStringLiteral("Добавить общий модуль"),
            QStringLiteral("Запись поддерживается только для файловой базы 1CD."));
        return;
    }
    QString name = QStringLiteral("ОбщийМодуль1");
    for (int number = 2;; ++number) {
        bool taken = false;
        for (const v8::metadata::cf::Category& category : cfReader_->configuration().categories) {
            for (const v8::metadata::cf::Object& object : category.objects) {
                if (toQString(object.name).compare(name, Qt::CaseInsensitive) == 0) {
                    taken = true;
                    break;
                }
            }
        }
        if (!taken) {
            break;
        }
        name = QStringLiteral("ОбщийМодуль%1").arg(number);
    }
    bool accepted = false;
    const QString typed = QInputDialog::getText(
                              this, QStringLiteral("Новый общий модуль"),
                              QStringLiteral("Имя общего модуля:"), QLineEdit::Normal, name,
                              &accepted)
                              .trimmed();
    if (!accepted || typed.isEmpty()) {
        return;
    }
    std::u16string nameError;
    if (!v8::metadata::isValidCatalogName(typed.toStdU16String(), &nameError)) {
        QMessageBox::warning(this, QStringLiteral("Недопустимое имя"), toQString(nameError));
        return;
    }
    if (QMessageBox::question(
            this, QStringLiteral("Добавить общий модуль «%1»?").arg(typed),
            QStringLiteral("В конфигурации появятся объект «%1» и файл его модуля.\n\n"
                           "Перед заменой файла базы рядом сохранится копия .bak-<дата>.\n"
                           "База должна быть закрыта в 1С:Предприятии.")
                .arg(typed)) != QMessageBox::Yes) {
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Общий модуль"), toQString(failure));
        return;
    }
    v8::metadata::CommonModuleDraft draft;
    draft.name = typed.toStdU16String();
    draft.synonym = draft.name;
    v8::metadata::CommonModuleResult result;
    if (!v8::metadata::addCommonModule(*editor, draft, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Общий модуль"), toQString(failure));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Общий модуль «%1» создан: файл модуля %2")
                     .arg(toQString(result.name), toQString(result.moduleElement)));
    appendConfigurationBootstrapOutput(result.configurationCreated, result.cachesReset);
    statusBar()->showMessage(
        QStringLiteral("Общий модуль создан; текст модуля — правый клик → «Модуль»"));
}

void MainWindow::addCatalogFromTree() {
    if (cfReader_ == nullptr) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        QMessageBox::information(
            this, QStringLiteral("Добавить справочник"),
            QStringLiteral("Запись пока поддерживается только для файловой базы 1CD.\n\n"
                           "Открыто: %1\nКонтейнеры конфигурации (.cf, .cfe) "
                           "остаются только для чтения (ADR-0032).")
                .arg(QFileInfo(cfPath_).fileName()));
        return;
    }

    // Свободное имя по образцу 1С: «Справочник1», «Справочник2», …
    QString name = QStringLiteral("Справочник1");
    for (int number = 2; catalogNameTaken(name); ++number) {
        name = QStringLiteral("Справочник%1").arg(number);
    }
    while (true) {
        bool accepted = false;
        const QString typed = QInputDialog::getText(this, QStringLiteral("Новый справочник"),
                                                    QStringLiteral("Имя справочника:"),
                                                    QLineEdit::Normal, name, &accepted);
        if (!accepted) {
            return;
        }
        std::u16string nameError;
        if (!v8::metadata::isValidCatalogName(typed.toStdU16String(), &nameError)) {
            QMessageBox::warning(this, QStringLiteral("Недопустимое имя"), toQString(nameError));
            continue;
        }
        if (catalogNameTaken(typed)) {
            QMessageBox::warning(
                this, QStringLiteral("Имя занято"),
                QStringLiteral("Справочник «%1» уже есть в конфигурации.").arg(typed.trimmed()));
            continue;
        }
        name = typed.trimmed();
        break;
    }

    const QString question =
        QStringLiteral("В базе %1 появится объект метаданных, его таблица (_ReferenceNN), "
                       "изменения в DBSCHEMA и DBNames.\n\n"
                       "Перед заменой файла рядом сохранится копия .bak-<дата>.\n"
                       "База должна быть закрыта в 1С:Предприятии.\n\nПродолжить?")
            .arg(QFileInfo(toQString(database.u16string())).fileName());
    if (QMessageBox::question(this, QStringLiteral("Добавить справочник «%1»?").arg(name),
                              question) != QMessageBox::Yes) {
        return;
    }

    CatalogCreate::Report report;
    createCatalog(name, true, &report);
}

bool MainWindow::createCatalog(const QString& name, bool interactive,
                               CatalogCreate::Report* report) {
    if (cfReader_ == nullptr) {
        return false;
    }

    CatalogCreate::Request request;
    request.path = std::filesystem::path(cfPath_.toStdU16String());
    request.name = name.toStdU16String();

    // Файл базы освобождается до записи: Reader держит его открытым на чтение,
    // а правка заменяет целевой файл целиком (ADR-0024).
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    cfReader_.reset();
    closeModuleTabs();
    rootModules_.clear();
    rootModulesLoaded_ = false;
    std::u16string error;
    CatalogCreate::Report written;
    const bool created = CatalogCreate::create(request, &written, &error);
    QGuiApplication::restoreOverrideCursor();

    // Дерево строится заново из файла — и после записи, и после ошибки:
    // прежний Reader уже закрыт, а на экране должен остаться открытый объект.
    openPath(cfPath_, interactive ? FailureReport::Dialog : FailureReport::Output);

    if (!created) {
        const QString message = toQString(error);
        // В консоли smoke-прогона ошибка видна только так: панель «Сообщения»
        // никто не читает.
        qWarning("v8designer: справочник «%s» не создан: %s", qUtf8Printable(name),
                 qUtf8Printable(message));
        appendOutput(message);
        showMessagesDock();
        statusBar()->showMessage(
            QStringLiteral("Справочник «%1» не добавлен: %2").arg(name, message));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Справочник не добавлен"), message);
        }
        return false;
    }

    QStringList lines;
    lines << QStringLiteral("Справочник «%1» создан: файл %2, таблица %3 (номер %4 в DBNames).")
                 .arg(name, toQString(written.uuid), toQString(written.tableName))
                 .arg(static_cast<qulonglong>(written.tableNumber));
    if (written.configurationCreated) {
        lines << QStringLiteral("База была пустой: создана первая конфигурация — «Конфигурация» "
                                "с языком «Русский»; справочник записан уже в неё.");
    }
    if (written.cachesReset != 0) {
        lines << QStringLiteral("Кэши метаданных PARAMS сброшены (%1): платформа соберёт их "
                                "заново при следующем изменении структуры базы.")
                     .arg(static_cast<qulonglong>(written.cachesReset));
    }
    if (!written.backupPath.empty()) {
        lines << QStringLiteral("Резервная копия: %1")
                     .arg(QFileInfo(toQString(written.backupPath.u16string())).fileName());
    }
    for (const QString& line : lines) {
        appendOutput(line);
    }
    // Новый объект сразу показывается в дереве — так же, как 1С оставляет
    // выделенным только что созданный объект.
    selectTreeNode(name);
    statusBar()->showMessage(lines.front());
    if (report != nullptr) {
        *report = written;
    }
    if (interactive) {
        QMessageBox::information(this, QStringLiteral("Справочник создан"),
                                 lines.join(QLatin1Char('\n')));
    }
    return true;
}

void MainWindow::openRootModule(int moduleIndex) {
    if (cfReader_ == nullptr) {
        return;
    }
    const std::vector<v8::metadata::cf::RootModule>& modules = rootModules();
    if (moduleIndex < 0 || moduleIndex >= static_cast<int>(modules.size())) {
        return;
    }
    const v8::metadata::cf::RootModule& module = modules[moduleIndex];
    CatalogModuleBinding binding;
    binding.rootModule = true;
    binding.rootKind = module.kind;
    // У отсутствующего модуля элемента ещё нет: читаем имя слота из базы,
    // чтобы вкладка сразу знала, какой файл создаст Ctrl+S.
    std::u16string elementName = module.elementName;
    std::u16string text = module.text;
    if (elementName.empty()) {
        const std::filesystem::path database =
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
        v8::metadata::RootModuleReadResult read;
        std::u16string failure;
        if (!database.empty() &&
            v8::metadata::readRootModule(database, module.kind, &read, &failure)) {
            elementName = read.elementName;
            text = read.text;
        } else if (!failure.empty()) {
            appendOutput(toQString(failure));
            return;
        }
    }
    openModuleTab(toQString(module.title), toQString(elementName), toQString(text),
                  module.present, &binding, toQString(module.title));
}

bool MainWindow::activateSelectedTreeNode() {
    if (tree_ == nullptr) {
        return false;
    }
    QTreeWidgetItem* item = tree_->currentItem();
    if (item == nullptr) {
        return false;
    }
    activateCfObject(item);
    return true;
}

void MainWindow::activateCfObject(QTreeWidgetItem* item) {
    if (cfReader_ == nullptr || item == nullptr) {
        return;
    }
    const int kind = item->data(0, NodeKindRole).toInt();
    // Двойной клик по форме или макету открывает их содержимое, как в
    // конфигураторе 1С: у этих узлов нет своего модуля, и раньше они вели
    // только в палитру свойств (ADR-0019).
    if (kind == static_cast<int>(TreeNodeKind::Attribute)) {
        openCfEntry(item);
        return;
    }
    if (kind != static_cast<int>(TreeNodeKind::Object)) {
        return;
    }
    const QVariant categoryData = item->data(0, CategoryIndexRole);
    const QVariant objectData = item->data(0, ObjectIndexRole);
    if (!categoryData.isValid() || !objectData.isValid()) {
        return;
    }
    const int categoryIndex = categoryData.toInt();
    const int objectIndex = objectData.toInt();
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return;
    }
    const v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];

    // У общих форм и общих макетов нет состава: тело объекта — это и есть
    // форма или макет, поэтому конфигуратор 1С открывает их по двойному клику.
    if (object.typeTitle == u"Общая форма" || object.typeTitle == u"Общий макет") {
        openObjectPayload(object);
        return;
    }

    // Модуль открывается двойным кликом только у видов, где он и есть всё
    // содержимое объекта; у справочника двойной клик оставляет свойства, как в
    // 1С, где модули открываются своим действием.
    const int moduleIndex = v8::metadata::cf::defaultObjectModuleIndex(category.guid);
    if (moduleIndex < 0) {
        return;
    }
    openObjectModule(categoryIndex, objectIndex, moduleIndex);
}

void MainWindow::openCfEntry(QTreeWidgetItem* item) {
    if (cfReader_ == nullptr || item == nullptr) {
        return;
    }
    if (item->data(0, NodeKindRole).toInt() != static_cast<int>(TreeNodeKind::Attribute)) {
        return;
    }
    const QVariant categoryData = item->data(0, CategoryIndexRole);
    const QVariant objectData = item->data(0, ObjectIndexRole);
    const QVariant sectionData = item->data(0, SectionIndexRole);
    const QVariant entryData = item->data(0, EntryIndexRole);
    if (!categoryData.isValid() || !objectData.isValid() || !sectionData.isValid() ||
        !entryData.isValid()) {
        return;
    }

    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    const int categoryIndex = categoryData.toInt();
    const int objectIndex = objectData.toInt();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];

    const int sectionIndex = sectionData.toInt();
    if (sectionIndex < 0 || sectionIndex >= static_cast<int>(object.sections.size())) {
        return;
    }
    const v8::metadata::cf::Section& section = object.sections[sectionIndex];
    if (section.kind != v8::metadata::cf::SectionKind::Forms &&
        section.kind != v8::metadata::cf::SectionKind::Templates) {
        return;
    }

    const int entryIndex = entryData.toInt();
    if (entryIndex < 0 || entryIndex >= static_cast<int>(section.entries.size())) {
        return;
    }
    const v8::metadata::cf::Entry& entry = section.entries[entryIndex];

    QString title = toQString(entry.displayName());
    if (title.isEmpty()) {
        title = toQString(entry.guid);
    }
    if (entry.guid.empty()) {
        showContentMessage(title, title,
                           QStringLiteral("В файле нет GUID элемента: содержимое не найдено."));
        return;
    }

    const std::u16string elementName = v8::metadata::cf::referencePayloadName(entry.guid);
    std::vector<std::uint8_t> payload;
    std::u16string error;
    if (!cfReader_->readElementPayload(elementName, &payload, &error)) {
        // У внешнего макета без тела элемента `<uuid>.0` нет — это штатное
        // пустое состояние, а не ошибка чтения.  Остальные случаи показываем.
        const bool emptyExternalTemplate =
            section.kind == v8::metadata::cf::SectionKind::Templates &&
            isExternalConfiguration(configuration) && !cfReader_->hasElement(elementName);
        if (!emptyExternalTemplate) {
            showContentMessage(toQString(elementName), title,
                               QStringLiteral("Не удалось прочитать элемент %1:\n%2")
                                   .arg(toQString(elementName), toQString(error)));
            return;
        }
    }

    const QString key = toQString(elementName);
    if (section.kind == v8::metadata::cf::SectionKind::Forms) {
        const QString formCatalog =
            category.typeTitle == u"Справочник" ? toQString(object.name) : QString();
        const QString formDocument =
            category.typeTitle == u"Документ" ? toQString(object.name) : QString();
        const v8::form::ObjectInfo objectInfo = formObjectInfo(*cfReader_, object);
        openFormTab(title, key, payload, formCatalog, toQString(entry.name), &objectInfo,
                    formDocument);
    } else {
        BaseTemplateRef ref;
        if (v8::metadata::isTemplateOwnerKind(object.typeTitle)) {
            ref.kind = object.typeTitle;
            ref.ownerName = object.name;
            ref.name = entry.name;
            ref.external = isExternalConfiguration(configuration);
        }
        openTemplateTab(title, key, payload, ref);
    }
}

bool MainWindow::applyCatalogEdit(const CatalogEdit::Request& request, const QString& title,
                                  bool interactive) {
    // Файл базы освобождается до записи: Reader держит его открытым на чтение,
    // а правка заменяет целевой файл целиком (ADR-0024).
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    cfReader_.reset();
    closeModuleTabs();
    rootModules_.clear();
    rootModulesLoaded_ = false;
    std::u16string error;
    CatalogEdit::Report written;
    const bool updated = CatalogEdit::update(request, &written, &error);
    QGuiApplication::restoreOverrideCursor();

    // Дерево строится заново из файла — и после записи, и после ошибки.
    openPath(cfPath_, interactive ? FailureReport::Dialog : FailureReport::Output);

    if (!updated) {
        const QString message = toQString(error);
        qWarning("v8designer: правка справочника не выполнена: %s", qUtf8Printable(message));
        appendOutput(message);
        showMessagesDock();
        statusBar()->showMessage(QStringLiteral("Правка не выполнена: %1").arg(message));
        if (interactive) {
            QMessageBox::warning(this, title, message);
        }
        return false;
    }

    QStringList lines;
    if (written.name != written.oldName) {
        lines << QStringLiteral("Справочник «%1» переименован в «%2».")
                     .arg(toQString(written.oldName), toQString(written.name));
    } else {
        lines << QStringLiteral("Свойства справочника «%1» изменены.").arg(toQString(written.name));
    }
    if (request.synonym.has_value()) {
        lines << (written.synonym.empty()
                      ? QStringLiteral("Синоним очищен.")
                      : QStringLiteral("Синоним: «%1».").arg(toQString(written.synonym)));
    }
    if (request.comment.has_value()) {
        lines << (written.comment.empty()
                      ? QStringLiteral("Комментарий очищен.")
                      : QStringLiteral("Комментарий: «%1».").arg(toQString(written.comment)));
    }
    const std::pair<QString, const std::u16string*> presentationLines[] = {
        {QStringLiteral("Представление объекта"), &written.objectPresentation},
        {QStringLiteral("Расширенное представление объекта"),
         &written.extendedObjectPresentation},
        {QStringLiteral("Представление списка"), &written.listPresentation},
        {QStringLiteral("Расширенное представление списка"), &written.extendedListPresentation},
        {QStringLiteral("Пояснение"), &written.explanation},
    };
    for (const auto& [fieldTitle, value] : presentationLines) {
        if (value->empty()) {
            continue;
        }
        lines << QStringLiteral("%1: «%2».").arg(fieldTitle, toQString(*value));
    }
    if (!written.backupPath.empty()) {
        lines << QStringLiteral("Резервная копия: %1")
                     .arg(QFileInfo(toQString(written.backupPath.u16string())).fileName());
    }
    for (const QString& line : lines) {
        appendOutput(line);
    }
    // Переименованный объект остаётся выделенным, как в конфигураторе 1С.
    selectTreeNode(toQString(written.name));
    statusBar()->showMessage(lines.front());
    if (interactive) {
        QMessageBox::information(this, title, lines.join(QLatin1Char('\n')));
    }
    return true;
}

bool MainWindow::editCatalog(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];

    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        QMessageBox::information(
            this, QStringLiteral("Свойства справочника"),
            QStringLiteral("Запись поддерживается только для файловой базы 1CD.\n\n"
                           "Открыто: %1\nКонтейнеры конфигурации (.cf, .cfe) "
                           "остаются только для чтения (ADR-0032).")
                .arg(QFileInfo(cfPath_).fileName()));
        return false;
    }

    // Диалог показывает то, что записано в базе, а не в дереве: свойства
    // представлений и пояснение дерево не читает (ADR-0039).
    std::u16string readError;
    v8::metadata::CatalogUpdateResult current;
    if (!v8::metadata::readCatalogProperties(database, object.name, &current, &readError)) {
        QMessageBox::warning(this, QStringLiteral("Свойства справочника"),
                             toQString(readError));
        return false;
    }

    const QString oldName = toQString(current.name);
    const QString oldSynonym = toQString(current.synonym);
    const QString oldComment = toQString(current.comment);
    const QString oldObjectPresentation = toQString(current.objectPresentation);
    const QString oldExtendedObjectPresentation = toQString(current.extendedObjectPresentation);
    const QString oldListPresentation = toQString(current.listPresentation);
    const QString oldExtendedListPresentation = toQString(current.extendedListPresentation);
    const QString oldExplanation = toQString(current.explanation);

    CatalogEditDialog dialog(oldName, oldSynonym, oldComment, oldObjectPresentation,
                             oldExtendedObjectPresentation, oldListPresentation,
                             oldExtendedListPresentation, oldExplanation, this);
    while (dialog.exec() == QDialog::Accepted) {
        const QString newName = dialog.name();
        std::u16string nameError;
        if (!v8::metadata::isValidCatalogName(newName.toStdU16String(), &nameError)) {
            QMessageBox::warning(this, QStringLiteral("Недопустимое имя"), toQString(nameError));
            continue;
        }
        if (newName != oldName && catalogNameTaken(newName)) {
            QMessageBox::warning(
                this, QStringLiteral("Имя занято"),
                QStringLiteral("Справочник «%1» уже есть в конфигурации.").arg(newName));
            continue;
        }

        CatalogEdit::Request request;
        request.path = std::filesystem::path(cfPath_.toStdU16String());
        request.object = current.name;
        if (newName != oldName) {
            request.name = newName.toStdU16String();
        }
        if (dialog.synonym() != oldSynonym) {
            request.synonym = dialog.synonym().toStdU16String();
        }
        if (dialog.comment() != oldComment) {
            request.comment = dialog.comment().toStdU16String();
        }
        if (dialog.objectPresentation() != oldObjectPresentation) {
            request.objectPresentation = dialog.objectPresentation().toStdU16String();
        }
        if (dialog.extendedObjectPresentation() != oldExtendedObjectPresentation) {
            request.extendedObjectPresentation = dialog.extendedObjectPresentation().toStdU16String();
        }
        if (dialog.listPresentation() != oldListPresentation) {
            request.listPresentation = dialog.listPresentation().toStdU16String();
        }
        if (dialog.extendedListPresentation() != oldExtendedListPresentation) {
            request.extendedListPresentation =
                dialog.extendedListPresentation().toStdU16String();
        }
        if (dialog.explanation() != oldExplanation) {
            request.explanation = dialog.explanation().toStdU16String();
        }
        if (!request.name.has_value() && !request.synonym.has_value() &&
            !request.comment.has_value() && !request.objectPresentation.has_value() &&
            !request.extendedObjectPresentation.has_value() &&
            !request.listPresentation.has_value() &&
            !request.extendedListPresentation.has_value() && !request.explanation.has_value()) {
            statusBar()->showMessage(QStringLiteral("Изменений нет"));
            return false;
        }
        return applyCatalogEdit(request, QStringLiteral("Свойства справочника"), interactive);
    }
    return false;
}

bool MainWindow::renameCatalog(const QString& from, const QString& to) {
    if (cfReader_ == nullptr) {
        return false;
    }
    CatalogEdit::Request request;
    request.path = std::filesystem::path(cfPath_.toStdU16String());
    request.object = from.toStdU16String();
    request.name = to.toStdU16String();
    return applyCatalogEdit(request, QStringLiteral("Переименование справочника"), false);
}

bool MainWindow::openFormByName(const QString& objectQuery, const QString& formQuery) {
    return openContentByName(objectQuery, formQuery, v8::metadata::cf::SectionKind::Forms);
}

bool MainWindow::selectOpenFormItem(const QString& name) {
    if (tabs_ == nullptr) {
        return false;
    }
    auto* view = dynamic_cast<FormView*>(tabs_->currentWidget());
    if (view == nullptr) {
        return false;
    }
    // «Форма» — строка дерева структуры, а не имя элемента: панель показывает
    // свойства и события самой формы (ADR-0196).
    if (name.compare(QStringLiteral("Форма"), Qt::CaseInsensitive) == 0) {
        view->selectForm();
        return true;
    }
    return view->selectFormItem(name);
}

bool MainWindow::setOpenFormEvent(const QString& item, const QString& event,
                                  const QString& handler, bool save) {
    if (tabs_ == nullptr) {
        return false;
    }
    auto* view = dynamic_cast<FormView*>(tabs_->currentWidget());
    if (view == nullptr) {
        return false;
    }
    if (item.compare(QStringLiteral("Форма"), Qt::CaseInsensitive) == 0) {
        view->selectForm();
    } else if (!view->selectFormItem(item)) {
        return false;
    }
    // Тот же сигнал, что приходит из вкладки «События» панели свойств.
    view->applyExternalInspectorEvent(event, handler);
    return !save || view->saveExternalInspector();
}

bool MainWindow::setOpenFormHeader(const QString& field, const QString& value, bool save) {
    if (tabs_ == nullptr) {
        return false;
    }
    auto* view = dynamic_cast<FormView*>(tabs_->currentWidget());
    if (view == nullptr) {
        return false;
    }
    view->selectForm();
    // Поля называются как в панели свойств; значение вводится тем же путём,
    // что ввод в панели, поэтому smoke-проверка идёт через код пользователя
    // (ADR-0197).
    const QString key = field.trimmed();
    const QString lowered = key.toLower();
    if (lowered == QStringLiteral("заголовок") || lowered == QStringLiteral("title")) {
        view->applyExternalInspectorProperty(QStringLiteral("formTitle"), value);
    } else if (lowered == QStringLiteral("автозаголовок") ||
               lowered == QStringLiteral("autotitle")) {
        const QString flag = value.trimmed().toLower();
        view->applyExternalInspectorProperty(
            QStringLiteral("formAutoTitle"),
            flag == QStringLiteral("да") || flag == QStringLiteral("true") ||
                flag == QStringLiteral("1") || flag == QStringLiteral("yes"));
    } else if (lowered == QStringLiteral("командная панель") ||
               lowered == QStringLiteral("команднаяпанель") ||
               lowered == QStringLiteral("commandbar")) {
        const QString word = value.trimmed().toLower();
        int code = 1;
        if (word == QStringLiteral("нет") || word == QStringLiteral("none")) {
            code = 0;
        } else if (word == QStringLiteral("авто") || word == QStringLiteral("auto")) {
            code = 1;
        } else if (word == QStringLiteral("сверху") || word == QStringLiteral("top")) {
            code = 2;
        } else if (word == QStringLiteral("снизу") || word == QStringLiteral("bottom")) {
            code = 3;
        } else {
            return false;
        }
        view->applyExternalInspectorProperty(QStringLiteral("formCommandBar"), code);
    } else if (lowered == QStringLiteral("прокрутка") ||
               lowered == QStringLiteral("вертикальная прокрутка") ||
               lowered == QStringLiteral("verticalscroll")) {
        const QString word = value.trimmed().toLower();
        int code = -1;
        if (word == QStringLiteral("авто") || word == QStringLiteral("auto")) {
            code = 0;
        } else if (word == QStringLiteral("использовать") ||
                   word == QStringLiteral("use")) {
            code = 1;
        } else if (word == QStringLiteral("при необходимости") ||
                   word == QStringLiteral("useifnecessary")) {
            code = 2;
        } else if (word == QStringLiteral("без растягивания") ||
                   word == QStringLiteral("usewithoutstretch")) {
            code = 3;
        }
        if (code < 0) {
            return false;
        }
        view->applyExternalInspectorProperty(QStringLiteral("formVerticalScroll"), code);
    } else {
        return false;
    }
    return !save || view->saveSelectedFormItem();
}

bool MainWindow::selectOpenFormPage(int index) {
    if (tabs_ == nullptr || index < 0) {
        return false;
    }
    auto* view = dynamic_cast<FormView*>(tabs_->currentWidget());
    if (view == nullptr) {
        return false;
    }
    view->selectFormPage(index);
    return true;
}

bool MainWindow::setOpenFormPreviewWidth(int width) {
    if (tabs_ == nullptr) {
        return false;
    }
    auto* view = dynamic_cast<FormView*>(tabs_->currentWidget());
    if (view == nullptr) {
        return false;
    }
    view->setPreviewWidth(width);
    return true;
}

bool MainWindow::saveOpenForm() {
    if (tabs_ == nullptr) {
        return false;
    }
    auto* view = dynamic_cast<FormView*>(tabs_->currentWidget());
    if (view == nullptr) {
        return false;
    }
    // То же действие, что кнопка «Сохранить» панели свойств: пишет только
    // изменённое — заголовок и/или события формы (ADR-0197).
    return view->saveSelectedFormItem();
}

bool MainWindow::setOpenFormStructureFilter(const QString& text) {
    if (tabs_ == nullptr) {
        return false;
    }
    auto* view = dynamic_cast<FormView*>(tabs_->currentWidget());
    if (view == nullptr) {
        return false;
    }
    view->setStructureFilter(text);
    return true;
}

bool MainWindow::saveOpenFormItemTitle(const QString& name, const QString& title) {
    if (tabs_ == nullptr) {
        return false;
    }
    auto* view = dynamic_cast<FormView*>(tabs_->currentWidget());
    if (view == nullptr || !view->setFormItemTitle(name, title)) {
        return false;
    }
    // Вкладка перечитывается обработчиком внутри saveSelectedFormItem; провал
    // записи он показывает диалогом и возвращает false.
    return view->saveSelectedFormItem();
}

bool MainWindow::openTemplateByName(const QString& objectQuery, const QString& templateQuery) {
    return openContentByName(objectQuery, templateQuery, v8::metadata::cf::SectionKind::Templates);
}

void MainWindow::selectCfObjectNode(const v8::metadata::cf::Object& object) {
    if (tree_ == nullptr || cfReader_ == nullptr) {
        return;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    int categoryIndex = -1;
    int objectIndex = -1;
    for (int c = 0; c < static_cast<int>(configuration.categories.size()) && categoryIndex < 0;
         ++c) {
        v8::metadata::cf::Category& category = configuration.categories[c];
        for (int o = 0; o < static_cast<int>(category.objects.size()); ++o) {
            if (&category.objects[o] == &object) {
                categoryIndex = c;
                objectIndex = o;
                break;
            }
        }
    }
    if (categoryIndex < 0 || objectIndex < 0) {
        return;
    }
    QTreeWidgetItemIterator it(tree_);
    while (*it != nullptr) {
        QTreeWidgetItem* item = *it;
        ++it;
        if (item->data(0, NodeKindRole).toInt() != static_cast<int>(TreeNodeKind::Object)) {
            continue;
        }
        if (item->data(0, CategoryIndexRole).toInt() != categoryIndex ||
            item->data(0, ObjectIndexRole).toInt() != objectIndex) {
            continue;
        }
        for (QTreeWidgetItem* parent = item->parent(); parent != nullptr;
             parent = parent->parent()) {
            parent->setExpanded(true);
        }
        tree_->setCurrentItem(item);
        tree_->scrollToItem(item);
        return;
    }
}

bool MainWindow::openContentByName(const QString& objectQuery, const QString& entryQuery,
                                   v8::metadata::cf::SectionKind kind) {
    if (cfReader_ == nullptr || objectQuery.isEmpty()) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    const std::u16string query = objectQuery.toStdU16String();
    const std::u16string foldedQuery = v8::base::foldCase(query);

    const auto sameName = [](const v8::metadata::cf::Object& object, std::u16string_view value) {
        return v8::base::equalsIgnoreCase(object.name, value) ||
               v8::base::equalsIgnoreCase(object.synonym, value) ||
               v8::base::equalsIgnoreCase(object.displayName(), value);
    };
    v8::metadata::cf::Object* object = nullptr;
    v8::metadata::cf::Object* preferred = nullptr;
    const std::u16string_view bodyType =
        kind == v8::metadata::cf::SectionKind::Forms ? u"Общая форма" : u"Общий макет";
    for (v8::metadata::cf::Category& category : configuration.categories) {
        for (v8::metadata::cf::Object& candidate : category.objects) {
            if (!sameName(candidate, query)) {
                continue;
            }
            // Имя может совпасть у объектов разных коллекций (общая форма и
            // план обмена «АвтономнаяРабота»): для формы/макета предпочитаем
            // объект, который сам является телом.
            if (candidate.typeTitle == bodyType) {
                preferred = &candidate;
                break;
            }
            if (object == nullptr) {
                object = &candidate;
            }
        }
        if (preferred != nullptr) {
            break;
        }
    }
    if (preferred != nullptr) {
        object = preferred;
    }
    if (object == nullptr) {
        for (v8::metadata::cf::Category& category : configuration.categories) {
            for (v8::metadata::cf::Object& candidate : category.objects) {
                if (v8::base::foldCase(candidate.displayName()).find(foldedQuery) !=
                    std::u16string::npos) {
                    object = &candidate;
                    break;
                }
            }
            if (object != nullptr) {
                break;
            }
        }
    }
    if (object == nullptr || !cfReader_->loadSections(*object)) {
        return false;
    }
    // Общая форма и общий макет — сами себе тело: состава у них нет.
    if ((kind == v8::metadata::cf::SectionKind::Forms && object->typeTitle == u"Общая форма") ||
        (kind == v8::metadata::cf::SectionKind::Templates && object->typeTitle == u"Общий макет")) {
        selectCfObjectNode(*object);
        openObjectPayload(*object);
        return true;
    }
    const v8::metadata::cf::Section* section = object->section(kind);
    if (section == nullptr) {
        return false;
    }
    const std::u16string entryName = entryQuery.toStdU16String();
    const std::u16string foldedEntry = v8::base::foldCase(entryName);
    const v8::metadata::cf::Entry* entry = nullptr;
    for (const v8::metadata::cf::Entry& candidate : section->entries) {
        if (v8::base::equalsIgnoreCase(candidate.name, entryName) ||
            v8::base::equalsIgnoreCase(candidate.synonym, entryName) ||
            v8::base::equalsIgnoreCase(candidate.displayName(), entryName) ||
            (!candidate.guid.empty() && v8::base::equalsIgnoreCase(candidate.guid, entryName))) {
            entry = &candidate;
            break;
        }
    }
    if (entry == nullptr) {
        for (const v8::metadata::cf::Entry& candidate : section->entries) {
            if (v8::base::foldCase(candidate.displayName()).find(foldedEntry) !=
                std::u16string::npos) {
                entry = &candidate;
                break;
            }
        }
    }
    if (entry == nullptr || entry->guid.empty()) {
        return false;
    }
    const std::u16string elementName = v8::metadata::cf::referencePayloadName(entry->guid);
    std::vector<std::uint8_t> payload;
    std::u16string error;
    if (!cfReader_->readElementPayload(elementName, &payload, &error)) {
        const bool emptyExternalTemplate = kind == v8::metadata::cf::SectionKind::Templates &&
                                           isExternalConfiguration(cfReader_->configuration()) &&
                                           !cfReader_->hasElement(elementName);
        if (!emptyExternalTemplate) {
            return false;
        }
    }
    const QString title = toQString(entry->displayName());
    const QString key = toQString(elementName);
    selectCfObjectNode(*object);
    if (kind == v8::metadata::cf::SectionKind::Forms) {
        const QString formCatalog =
            object->typeTitle == u"Справочник" ? toQString(object->name) : QString();
        const QString formDocument =
            object->typeTitle == u"Документ" ? toQString(object->name) : QString();
        const v8::form::ObjectInfo objectInfo = formObjectInfo(*cfReader_, *object);
        openFormTab(title, key, payload, formCatalog, toQString(entry->name), &objectInfo,
                    formDocument);
    } else {
        BaseTemplateRef ref;
        if (v8::metadata::isTemplateOwnerKind(object->typeTitle)) {
            ref.kind = object->typeTitle;
            ref.ownerName = object->name;
            ref.name = entry->name;
            ref.external = isExternalConfiguration(cfReader_->configuration());
        }
        openTemplateTab(title, key, payload, ref);
    }
    return true;
}

void MainWindow::openObjectPayload(const v8::metadata::cf::Object& object) {
    if (cfReader_ == nullptr || object.guid.empty()) {
        return;
    }
    const std::u16string elementName = v8::metadata::cf::referencePayloadName(object.guid);
    std::vector<std::uint8_t> payload;
    std::u16string error;
    if (!cfReader_->readElementPayload(elementName, &payload, &error)) {
        showContentMessage(toQString(elementName), toQString(object.displayName()),
                           QStringLiteral("Не удалось прочитать элемент %1:\n%2")
                               .arg(toQString(elementName), toQString(error)));
        return;
    }
    const QString title = toQString(object.displayName());
    const QString key = toQString(elementName);
    if (object.typeTitle == u"Общая форма") {
        openFormTab(title, key, payload);
    } else {
        BaseTemplateRef ref;
        ref.kind = u"CommonTemplate";
        ref.name = object.name;
        ref.common = true;
        openTemplateTab(title, key, payload, ref);
    }
}

void MainWindow::openControlGallery() {
    auto* gallery = new v8::formui::ControlGallery(tabs_);
    // Галерея сама пересобирает страницу после переключения; окно должно
    // подхватить новый акцент и перекрасить остальные открытые формы.
    connect(gallery, &v8::formui::ControlGallery::themeChanged, this,
            [this] { applyAppearance(true, false); });
    connect(gallery, &v8::formui::ControlGallery::appearanceChanged, this,
            [this] { applyAppearance(true, false); });
    addContentTab(QStringLiteral("formui-gallery"), QStringLiteral("Элементы управления"), gallery);
}

void MainWindow::newForm() {
    auto* designer = new FormDesigner(tabs_, true);
    addDesignerTab(designer);
    statusBar()->showMessage(QStringLiteral("Новая форма"));
}

FormDesigner* MainWindow::currentDesigner() const {
    if (tabs_ == nullptr) {
        return nullptr;
    }
    return designerTabs_.value(tabs_->currentWidget(), nullptr);
}

bool MainWindow::selectDesignerElement(const QString& name) {
    FormDesigner* designer = currentDesigner();
    return designer != nullptr && designer->selectElementByName(name);
}

void MainWindow::addDesignerTab(FormDesigner* designer) {
    if (designer == nullptr) {
        return;
    }
    const int index = tabs_->addTab(designer, designer->displayTitle());
    designerTabs_.insert(designer, designer);
    attachDocumentPanels(designer, designer->structurePanel());
    // Окно формы раскрывается на всю рабочую область, как документ в
    // Конфигураторе 1С: панели живут в доках, и окно формы — это полотно.
    if (QMdiSubWindow* sub = tabs_->subWindowFor(designer)) {
        sub->showMaximized();
    }
    tabs_->setTabToolTip(index, designer->filePath().isEmpty() ? QStringLiteral("Новая форма")
                                                               : designer->filePath());

    connect(designer, &FormDesigner::titleChanged, this, [this, designer] {
        updateDesignerTabTitle(designer);
    });
    connect(designer, &FormDesigner::dirtyChanged, this, [this, designer](bool) {
        updateDesignerTabTitle(designer);
        updateDesignerActions();
    });
    connect(designer, &FormDesigner::statusMessage, this,
            [this](const QString& text) { statusBar()->showMessage(text, 6000); });
    connect(designer, &FormDesigner::canUndoChanged, this,
            [this](bool) { updateDesignerActions(); });
    connect(designer, &FormDesigner::canRedoChanged, this,
            [this](bool) { updateDesignerActions(); });
    connect(designer, &FormDesigner::selectionChanged, this,
            [this](bool) { updateDesignerActions(); });

    tabs_->setCurrentWidget(designer);
    updateDesignerActions();
    updateDocumentPanels();
}

void MainWindow::updateDesignerTabTitle(FormDesigner* designer) {
    if (designer == nullptr) {
        return;
    }
    const int index = tabs_->indexOf(designer);
    if (index < 0) {
        return;
    }
    tabs_->setTabText(index, designer->displayTitle());
    tabs_->setTabToolTip(index, designer->filePath().isEmpty() ? QStringLiteral("Новая форма")
                                                               : designer->filePath());
}

void MainWindow::closeDesigner(FormDesigner* designer) {
    if (designer == nullptr || !maybeCloseDesigner(designer)) {
        return;
    }
    const QString path = designer->filePath();
    const int index = tabs_->indexOf(designer);
    if (index >= 0) {
        tabs_->removeTab(index);
    }
    designerTabs_.remove(designer);
    if (!path.isEmpty()) {
        designerPaths_.remove(QFileInfo(path).absoluteFilePath());
    }
    detachDocumentPanels(designer);
    designer->deleteLater();
    updateDesignerActions();
    updateDocumentPanels();
}

void MainWindow::closeCurrentForm() {
    if (v8::mxledit::MxlEditor* editor = currentMxlEditor()) {
        if (!maybeCloseMxlEditor(editor)) {
            return;
        }
        const int index = tabs_->indexOf(editor);
        if (index >= 0) {
            tabs_->removeTab(index);
        }
        for (auto it = contentTabs_.begin(); it != contentTabs_.end(); ++it) {
            if (it.value() == editor) {
                contentTabs_.erase(it);
                break;
            }
        }
        mxlEditors_.remove(editor);
        baseTemplates_.remove(editor);
        detachDocumentPanels(editor);
        editor->deleteLater();
        updateDesignerActions();
        updateDocumentPanels();
        return;
    }
    if (auto* designer = currentDesigner()) {
        closeDesigner(designer);
    }
}

bool MainWindow::maybeCloseDesigner(FormDesigner* designer) {
    if (designer == nullptr || !designer->isDirty()) {
        return true;
    }
    QMessageBox box(
        QMessageBox::Question, QStringLiteral("Несохранённая форма"),
        QStringLiteral("Форма «%1» изменена. Сохранить изменения?").arg(designer->displayTitle()),
        QMessageBox::NoButton, this);
    QAbstractButton* save = box.addButton(QStringLiteral("Сохранить"), QMessageBox::AcceptRole);
    QAbstractButton* discard =
        box.addButton(QStringLiteral("Не сохранять"), QMessageBox::DestructiveRole);
    QAbstractButton* cancel = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(qobject_cast<QPushButton*>(save));
    box.exec();
    if (box.clickedButton() == cancel || box.clickedButton() == nullptr) {
        return false;
    }
    if (box.clickedButton() == discard) {
        return true;
    }

    QString error;
    if (designer->filePath().isEmpty()) {
        QString path = QFileDialog::getSaveFileName(
            this, QStringLiteral("Сохранить форму"), QStringLiteral("form.v8form"),
            QStringLiteral("Форма v8toolkit (*.v8form);;JSON (*.json);;Все файлы (*)"));
        if (path.isEmpty()) {
            return false;
        }
        path = ensureFormSuffix(path);
        if (!designer->saveAs(path, &error)) {
            QMessageBox::warning(this, QStringLiteral("Не удалось сохранить форму"), error);
            return false;
        }
        designerPaths_.insert(QFileInfo(path).absoluteFilePath(), designer);
        updateDesignerTabTitle(designer);
    } else if (!designer->save(&error)) {
        QMessageBox::warning(this, QStringLiteral("Не удалось сохранить форму"), error);
        return false;
    }
    return true;
}

void MainWindow::saveCurrentForm() {
    FormDesigner* designer = currentDesigner();
    if (designer == nullptr) {
        return;
    }
    if (designer->filePath().isEmpty()) {
        saveCurrentFormAs();
        return;
    }
    QString error;
    if (!designer->save(&error)) {
        QMessageBox::warning(this, QStringLiteral("Не удалось сохранить форму"), error);
        return;
    }
    updateDesignerTabTitle(designer);
}

void MainWindow::saveCurrentFormAs() {
    FormDesigner* designer = currentDesigner();
    if (designer == nullptr) {
        return;
    }
    const QString oldPath = designer->filePath();
    QString path = oldPath.isEmpty() ? QStringLiteral("form.v8form") : oldPath;
    path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Сохранить форму как"), path,
        QStringLiteral("Форма v8toolkit (*.v8form);;JSON (*.json);;Все файлы (*)"));
    if (path.isEmpty()) {
        return;
    }
    path = ensureFormSuffix(path);
    QString error;
    if (!designer->saveAs(path, &error)) {
        QMessageBox::warning(this, QStringLiteral("Не удалось сохранить форму"), error);
        return;
    }
    if (!oldPath.isEmpty() && oldPath != path) {
        designerPaths_.remove(QFileInfo(oldPath).absoluteFilePath());
    }
    designerPaths_.insert(QFileInfo(path).absoluteFilePath(), designer);
    updateDesignerTabTitle(designer);
    statusBar()->showMessage(QStringLiteral("Форма сохранена: ") + path, 6000);
}

void MainWindow::openFormDesignDialog() {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Открыть форму v8toolkit"), QString(),
        QStringLiteral("Форма v8toolkit (*.v8form);;JSON (*.json);;Все файлы (*)"));
    if (!path.isEmpty()) {
        openFormDesignFile(path, FailureReport::Dialog);
    }
}

bool MainWindow::openFormDesignFile(const QString& path, FailureReport report) {
    const QString absolute = QFileInfo(path).absoluteFilePath();
    if (auto* existing = designerPaths_.value(absolute)) {
        tabs_->setCurrentWidget(existing);
        return true;
    }

    auto* designer = new FormDesigner(tabs_, true);
    QString error;
    if (!designer->load(path, &error)) {
        if (report == FailureReport::Dialog) {
            QMessageBox::warning(this, QStringLiteral("Не удалось открыть форму"), error);
        } else {
            output_->clear();
            appendOutput(error);
            showMessagesDock();
        }
        statusBar()->showMessage(QStringLiteral("Не удалось открыть форму: %1").arg(error));
        delete designer;
        return false;
    }
    designerPaths_.insert(absolute, designer);
    addDesignerTab(designer);
    return true;
}

void MainWindow::updateDesignerActions() {
    FormDesigner* designer = currentDesigner();
    const bool active = designer != nullptr;
    const bool hasSelection = active && designer->hasSelection();
    v8::mxledit::MxlEditor* mxlEditor = currentMxlEditor();
    const bool mxlActive = mxlEditor != nullptr;
    auto* formView = tabs_ != nullptr ? dynamic_cast<FormView*>(tabs_->currentWidget())
                                      : nullptr;
    const bool externalFormTab = formView != nullptr && formView->isExternalEditing();
    // На вкладке модуля Ctrl+Z — стек текстового редактора, а не снимков формы.
    const bool formHistoryAllowed = formView != nullptr && !formView->isModuleTabCurrent();
    // Ctrl+S один: когда открыта вкладка модуля, он принадлежит ей, иначе —
    // форме.  Оба одновременно включёнными быть не могут.  У внешней формы
    // вкладка «Модуль» живёт внутри FormView, и Ctrl+S сохраняет её модуль.
    const bool moduleTab = tabs_ != nullptr && tabs_->currentWidget() != nullptr &&
                           moduleBindings_.contains(tabs_->currentWidget());
    if (saveModuleAction_ != nullptr) {
        saveModuleAction_->setEnabled(
            (moduleTab && moduleDirty_.value(tabs_->currentWidget(), false)) ||
            externalFormTab);
    }
    if (saveFormAction_ != nullptr) {
        saveFormAction_->setEnabled(active && !moduleTab);
    }
    if (saveMxlAction_ != nullptr) {
        saveMxlAction_->setEnabled(mxlActive);
    }
    if (saveMxlAsAction_ != nullptr) {
        saveMxlAsAction_->setEnabled(mxlActive);
    }
    if (mxlActive) {
        // У вкладки макета «Отменить» и «Повторить» — её undo-стек, а не формы.
        if (undoFormAction_ != nullptr) {
            undoFormAction_->setEnabled(mxlEditor->canUndo());
        }
        if (redoFormAction_ != nullptr) {
            redoFormAction_->setEnabled(mxlEditor->canRedo());
        }
        if (closeFormAction_ != nullptr) {
            closeFormAction_->setEnabled(true);
        }
        if (deleteFormAction_ != nullptr) {
            deleteFormAction_->setEnabled(false);
        }
        if (duplicateFormAction_ != nullptr) {
            duplicateFormAction_->setEnabled(false);
        }
        return;
    }
    if (saveFormAsAction_ != nullptr) {
        saveFormAsAction_->setEnabled(active);
    }
    if (closeFormAction_ != nullptr) {
        closeFormAction_->setEnabled(active);
    }
    if (undoFormAction_ != nullptr) {
        undoFormAction_->setEnabled((active && designer->canUndo()) ||
                                    (formHistoryAllowed && formView->canUndo()));
    }
    if (redoFormAction_ != nullptr) {
        redoFormAction_->setEnabled((active && designer->canRedo()) ||
                                    (formHistoryAllowed && formView->canRedo()));
    }
    if (deleteFormAction_ != nullptr) {
        deleteFormAction_->setEnabled(hasSelection);
    }
    if (duplicateFormAction_ != nullptr) {
        duplicateFormAction_->setEnabled(hasSelection);
    }
}

void MainWindow::closeEvent(QCloseEvent* event) {
    for (FormDesigner* designer : designerTabs_) {
        if (!maybeCloseDesigner(designer)) {
            event->ignore();
            return;
        }
    }
    for (v8::mxledit::MxlEditor* editor : mxlEditors_) {
        if (!maybeCloseMxlEditor(editor)) {
            event->ignore();
            return;
        }
    }
    for (QWidget* widget : contentTabs_) {
        auto* view = dynamic_cast<FormView*>(widget);
        if (view != nullptr && !maybeCloseFormView(view)) {
            event->ignore();
            return;
        }
    }
    saveUiState();
    QMainWindow::closeEvent(event);
}

QWidget* MainWindow::addContentTab(const QString& key, const QString& title, QWidget* content) {
    if (QWidget* existing = contentTabs_.value(key)) {
        tabs_->setCurrentWidget(existing);
        statusBar()->showMessage(QStringLiteral("Открыт: ") + title);
        if (content != nullptr) {
            content->deleteLater();
        }
        return existing;
    }
    const int index = tabs_->addTab(content, title);
    contentTabs_.insert(key, content);
    tabs_->setTabToolTip(index, QStringLiteral("%1\nЭлемент: %2").arg(title, key));
    tabs_->setCurrentWidget(content);
    statusBar()->showMessage(QStringLiteral("Открыт: ") + title);
    return content;
}

void MainWindow::showContentMessage(const QString& key, const QString& title, const QString& text) {
    auto* page = new QWidget(tabs_);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(16, 16, 16, 16);
    auto* label = new QLabel(text, page);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    layout->addWidget(label);
    layout->addStretch(1);
    addContentTab(key, title, page);
}

void MainWindow::addFieldToFormInDatabase(const QString& catalogName,
                                          const QString& formName,
                                          const QString& suggestedGroup) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString fieldName = QInputDialog::getText(
        this, QStringLiteral("Добавить поле формы"), QStringLiteral("Имя поля:"),
        QLineEdit::Normal, QStringLiteral("Поле1"), &ok);
    if (!ok || fieldName.trimmed().isEmpty()) {
        return;
    }
    // Реквизит по умолчанию — первый реквизит владельца формы: у документа
    // это его собственный реквизит, а не имя поля.  Список берётся из уже
    // открытой конфигурации, базу второй раз не открываем.
    QString defaultAttribute = fieldName.trimmed();
    if (cfReader_ != nullptr) {
        v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
        for (v8::metadata::cf::Category& category : configuration.categories) {
            for (v8::metadata::cf::Object& object : category.objects) {
                if (!v8::base::equalsIgnoreCase(object.name,
                                                catalogName.toStdU16String())) {
                    continue;
                }
                if (object.sections.empty()) {
                    cfReader_->loadSections(object);
                }
                const v8::metadata::cf::Section* attributes =
                    object.section(v8::metadata::cf::SectionKind::Attributes);
                if (attributes != nullptr && !attributes->entries.empty()) {
                    defaultAttribute = toQString(attributes->entries.front().name);
                }
            }
        }
    }
    const QString attribute = QInputDialog::getText(
        this, QStringLiteral("Добавить поле формы"),
        QStringLiteral("Реквизит объекта (справочника или документа):"),
        QLineEdit::Normal, defaultAttribute, &ok);
    if (!ok) {
        return;
    }
    const QString title = QInputDialog::getText(
        this, QStringLiteral("Добавить поле формы"), QStringLiteral("Заголовок:"),
        QLineEdit::Normal,
        attribute.trimmed().isEmpty() ? fieldName.trimmed() : attribute.trimmed(), &ok);
    if (!ok) {
        return;
    }
    const QString groupName = QInputDialog::getText(
        this, QStringLiteral("Добавить поле формы"),
        QStringLiteral("Группа (пусто — верхний уровень):"), QLineEdit::Normal,
        suggestedGroup, &ok);
    if (!ok) {
        return;
    }
    QString writeError;
    if (!writeFieldToFormInDatabase(catalogName, formName, fieldName, attribute, title,
                                    groupName, &writeError)) {
        QMessageBox::warning(this, QStringLiteral("Добавить поле формы"), writeError);
    }
}

void MainWindow::refreshOpenFormView(const std::u16string& formUuid, const QString& formName,
                                     const QString& selectName) {
    const QString formKey = toQString(formUuid) + QStringLiteral(".0");
    auto* openView = dynamic_cast<FormView*>(contentTabs_.value(formKey));
    if (openView == nullptr || cfReader_ == nullptr) {
        return;
    }
    std::vector<std::uint8_t> updatedPayload;
    std::u16string readError;
    if (!cfReader_->readElementPayload(formKey.toStdU16String(), &updatedPayload, &readError)) {
        return;
    }
    v8::form::Form updated;
    if (!v8::form::parseForm(updatedPayload, &updated, &readError)) {
        return;
    }
    // Обновление дерева после записи может увести фокус из MDI-окна формы;
    // если вкладка была активной до правки, возвращаем её активной и после
    // перечитывания, иначе текущая форма «пропадает» для снимков и панели.
    const bool wasCurrent = tabs_ != nullptr && tabs_->currentWidget() == openView;
    // Строка «Форма» — тоже выбор: после сохранения событий формы панель
    // должна остаться на форме, а не сброситься на пустое выделение (ADR-0196).
    const bool formSelected = openView->isFormSelected();
    openView->setForm(updated, formName, formKey);
    if (wasCurrent && tabs_ != nullptr) {
        tabs_->setCurrentWidget(openView);
    }
    if (formSelected) {
        openView->selectForm();
    } else if (!selectName.isEmpty()) {
        openView->selectFormItem(selectName);
    }
}

bool MainWindow::writeFieldToFormInDatabase(const QString& catalogName, const QString& formName,
                                            const QString& fieldName, const QString& attribute,
                                            const QString& title, const QString& groupName,
                                            QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::FormFieldDraft draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.name = fieldName.trimmed().toStdU16String();
    draft.attribute = attribute.trimmed().toStdU16String();
    draft.title = title.trimmed().toStdU16String();
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::addFormField(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    if (!groupName.trimmed().isEmpty()) {
        v8::metadata::FormFieldGroupMove move;
        move.catalog = draft.catalog;
        move.form = draft.form;
        move.field = draft.name;
        move.group = groupName.trimmed().toStdU16String();
        if (!v8::metadata::moveFormFieldToGroup(*editor, move, &result, &failure)) {
            editor->discard();
            reloadConfigurationSilently();
            if (error != nullptr) {
                *error = toQString(failure);
            }
            return false;
        }
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось применить изменение:\n%1")
                         .arg(toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    // Если форма уже открыта, показать новое поле сразу, не закрывая вкладку.
    refreshOpenFormView(result.uuid, formName,
                        groupName.trimmed().isEmpty() ? QString() : groupName.trimmed());
    appendOutput(groupName.trimmed().isEmpty()
                     ? QStringLiteral("В форму «%1» добавлено поле «%2»")
                           .arg(formName, fieldName.trimmed())
                     : QStringLiteral("В группу «%1» формы «%2» добавлено поле «%3»")
                           .arg(groupName.trimmed(), formName, fieldName.trimmed()));
    return true;
}

bool MainWindow::addFormFieldByName(const QString& objectName, const QString& formName,
                                    const QString& fieldName, const QString& attribute,
                                    const QString& title, const QString& group) {
    if (cfReader_ != nullptr && isExternalConfiguration(cfReader_->configuration())) {
        QString error;
        if (!writeFieldToFormInExternal(formName, fieldName, attribute, title, group, &error)) {
            appendOutput(QStringLiteral("Не удалось добавить поле «%1»: %2")
                             .arg(fieldName, error));
            qWarning("v8designer: поле «%s» не добавлено в форму «%s»: %s",
                     qUtf8Printable(fieldName), qUtf8Printable(formName),
                     qUtf8Printable(error));
            return false;
        }
        return true;
    }
    const QString attributeName = attribute.isEmpty() ? fieldName : attribute;
    const QString fieldTitle = title.isEmpty() ? attributeName : title;
    QString error;
    if (!writeFieldToFormInDatabase(objectName, formName, fieldName, attributeName, fieldTitle,
                                    group, &error)) {
        appendOutput(QStringLiteral("Не удалось добавить поле «%1»: %2")
                         .arg(fieldName, error));
        qWarning("v8designer: поле «%s» не добавлено в форму «%s»: %s",
                 qUtf8Printable(fieldName), qUtf8Printable(formName),
                 qUtf8Printable(error));
        return false;
    }
    return true;
}

bool MainWindow::updateFormItemInDatabase(const QString& catalogName,
                                         const QString& formName,
                                         const v8::form::Item& item, bool eventsChanged,
                                         QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    if (item.name.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("У элемента нет имени — сохранять нечего.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }

    v8::metadata::FormItemUpdate draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.name = item.name;
    draft.updateTitle = true;
    draft.title = item.title;
    draft.updateTooltip = true;
    draft.tooltip = item.tooltip;
    if (item.type == v8::form::ItemType::Field) {
        draft.updateVisible = true;
        draft.visible = item.visible;
        draft.updateEnabled = true;
        draft.enabled = item.enabled;
        draft.updateReadOnly = true;
        draft.readOnly = item.readOnly;
        draft.updateMultiLine = true;
        draft.multiLine = item.multiLine;
        draft.updateTitleLocation = true;
        draft.titleLocation = static_cast<int>(item.titleLocation);
        draft.updateWidth = true;
        draft.width = item.widthUnits;
        draft.updateHeight = true;
        draft.height = item.heightUnits;
    }
    if (item.type == v8::form::ItemType::Group) {
        draft.updateShowTitle = true;
        draft.showTitle = item.showTitle;
        draft.updateOrientation = true;
        draft.orientation = item.groupMode >= 0 ? item.groupMode
                                                : (item.orientation == 1 ? 1 : 0);
        draft.updateRepresentation = true;
        draft.representation = static_cast<int>(item.representation);
        draft.updateBehavior = true;
        draft.behavior = static_cast<int>(item.behavior);
        draft.updateCollapsed = true;
        draft.collapsed = item.collapsed;
        // Свойства записи группы из замера 8.3.27 (ADR-0185): пишутся все
        // сразу, как и остальные свойства элемента, — иначе сохранение
        // инспектора теряло бы значения, которых в прежней записи не было.
        // Только у обычной группы: у страницы и группы кнопок запись иная.
        if (item.groupKind == 5) {
        draft.updateVisible = true;
        draft.visible = item.visible;
        draft.updateEnabled = true;
        draft.enabled = item.enabled;
        draft.updateReadOnly = true;
        draft.readOnly = item.readOnly;
        draft.updateWidth = true;
        draft.width = item.widthUnits;
        draft.updateHeight = true;
        draft.height = item.heightUnits;
        draft.updateStretch = true;
        draft.horizontalStretch =
            item.hasHorizontalStretch ? (item.horizontalStretch ? 1 : 0) : 2;
        draft.verticalStretch = item.hasVerticalStretch ? (item.verticalStretch ? 1 : 0) : 2;
        draft.updateHorizontalSpacing = true;
        draft.horizontalSpacing = item.horizontalSpacing < 0 ? 0 : item.horizontalSpacing;
        draft.updateVerticalSpacing = true;
        draft.verticalSpacing = item.verticalSpacing < 0 ? 0 : item.verticalSpacing;
        draft.updateHorizontalAlign = true;
        draft.horizontalAlign =
            item.horizontalAlign >= 0 ? item.horizontalAlign : 3;
        draft.updateVerticalAlign = true;
        draft.verticalAlign =
            item.contentVerticalAlign >= 0 ? item.contentVerticalAlign : 3;
        draft.updateGroupHorizontalAlign = true;
        draft.groupHorizontalAlign =
            item.groupHorizontalAlign >= 0 ? item.groupHorizontalAlign : 3;
        draft.updateGroupVerticalAlign = true;
        draft.groupVerticalAlign =
            item.groupVerticalAlign >= 0 ? item.groupVerticalAlign : 3;
        draft.updateThroughAlign = true;
        draft.throughAlign = item.throughAlign < 0 ? 2 : item.throughAlign;
        draft.updateShowLeftMargin = true;
        draft.showLeftMargin = item.showLeftMargin != 0;
        draft.updateChildItemsWidth = true;
        draft.childItemsWidth = item.childItemsWidth < 0 ? 0 : item.childItemsWidth;
        draft.updateChildrenAlign = true;
        draft.childrenAlign = item.childrenAlign < 0 ? 1 : item.childrenAlign;
        draft.updateToolTipRepresentation = true;
        draft.toolTipRepresentation =
            item.toolTipRepresentation < 0 ? 0 : item.toolTipRepresentation;
        draft.updateBackColor = true;
        draft.backColor = item.backColor;
        draft.updateTitleTextColor = true;
        draft.titleTextColor = item.textColor;
        draft.updateCollapsedTitle = true;
        draft.collapsedTitle = item.collapsedTitle;
        }
    }
    // Обработчики событий элемента (ADR-0195): набор заменяется целиком, как и
    // в панели Конфигуратора — снятое событие исчезает из записи.  Неизмеренное
    // событие не пишется: писатель отклонил бы правку целиком (ADR-0191), а
    // неизменённый набор не трогаем — сохранение свойств не переписывает записи
    // событий.
    const std::u16string eventTag = v8::form::itemEventTag(item);
    if (eventsChanged && !eventTag.empty() && v8::form::itemEventsMeasured(item)) {
        draft.events.clear = true;
        draft.events.set = item.events;
        draft.createHandlers = true;
    }
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::updateFormItem(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось применить изменение:\n%1").arg(toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();

    // Перечитать открытую вкладку: FormView держит разобранную модель, а не
    // ссылку на базу; без этого после сохранения осталось бы старое превью.
    // `item` — копия на стеке вызывающего, перечитывание её не задевает.
    refreshOpenFormView(result.uuid, formName, toQString(item.name));
    appendOutput(QStringLiteral("Свойства элемента «%1» сохранены в форму «%2»")
                     .arg(toQString(item.name), formName));
    return true;
}

bool MainWindow::updateFormSettingsInDatabase(const QString& objectName,
                                              const QString& formName,
                                              const v8::form::Form& form,
                                              bool headerChanged, bool eventsChanged,
                                              QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    if (formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Имя формы пустое — сохранять нечего.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }

    v8::metadata::FormWriteResult result;
    if (headerChanged) {
        // Заголовок (поле 10), автозаголовок (9) и командная панель (17) —
        // замер ADR-0197; вертикальная прокрутка — два поля блока из 24 полей
        // в конце заголовка (ADR-0198).
        v8::metadata::FormHeaderUpdate header;
        header.catalog = objectName.toStdU16String();
        header.form = formName.toStdU16String();
        header.updateTitle = true;
        header.title = form.title;
        header.updateAutoTitle = true;
        header.autoTitle = form.autoTitle;
        header.updateCommandBarLocation = true;
        header.commandBarLocation = form.commandBarLocation;
        header.updateVerticalScroll = true;
        header.verticalScroll = v8::form::scrollPolicyCode(form.verticalScroll);
        if (!v8::metadata::updateFormHeader(*editor, header, &result, &failure)) {
            editor->discard();
            reloadConfigurationSilently();
            if (error != nullptr) {
                *error = toQString(failure);
            }
            return false;
        }
    }
    if (eventsChanged) {
        // События самой формы (ADR-0196): набор заменяется целиком, как в
        // панели событий; `createHandlers` дописывает в модуль формы заготовки
        // процедур — так делает Конфигуратор (ADR-0193).  Запись идёт в ту же
        // стадию, поэтому применяется вместе с заголовком, одним проходом
        // (ADR-0197).
        v8::metadata::FormEventsUpdate events;
        events.catalog = objectName.toStdU16String();
        events.form = formName.toStdU16String();
        events.events.clear = true;
        events.events.set = form.events;
        events.createHandlers = true;
        if (!v8::metadata::updateFormEvents(*editor, events, &result, &failure)) {
            editor->discard();
            reloadConfigurationSilently();
            if (error != nullptr) {
                *error = toQString(failure);
            }
            return false;
        }
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось применить изменение:\n%1").arg(toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    // Вкладка перечитывается: `refreshOpenFormView` оставляет выделение на
    // строке формы, если оно там было.
    refreshOpenFormView(result.uuid, formName, QString());
    if (headerChanged) {
        appendOutput(QStringLiteral("Заголовок формы «%1» сохранён").arg(formName));
    }
    if (eventsChanged) {
        appendOutput(QStringLiteral("События формы «%1» сохранены").arg(formName));
    }
    if (!result.handlersCreated.empty()) {
        appendOutput(QStringLiteral("Заготовки процедур: %1")
                         .arg(static_cast<int>(result.handlersCreated.size())));
    }
    return true;
}

bool MainWindow::readFormPayloadSnapshotInDatabase(const QString& objectName,
                                                    const QString& formName, QByteArray* bytes,
                                                    QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (bytes == nullptr) {
        if (error != nullptr) {
            *error = QStringLiteral("Не передано место для снимка формы.");
        }
        return false;
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    std::u16string text;
    std::u16string uuid;
    std::u16string failure;
    if (!v8::metadata::readFormPayloadText(database, objectName.toStdU16String(),
                                           formName.toStdU16String(), &text, &uuid,
                                           &failure)) {
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    *bytes = toQString(text).toUtf8();
    return true;
}

bool MainWindow::restoreFormPayloadInDatabase(const QString& objectName,
                                               const QString& formName,
                                               const QByteArray& bytes, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::FormWriteResult result;
    const std::u16string snapshot = QString::fromUtf8(bytes).toStdU16String();
    if (!v8::metadata::replaceFormPayloadText(*editor, objectName.toStdU16String(),
                                               formName.toStdU16String(), snapshot, &result,
                                               &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось применить отмену:\n%1").arg(toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    refreshOpenFormView(result.uuid, formName, QString());
    return true;
}

void MainWindow::removeFieldFromFormInDatabase(const QString& catalogName,
                                                const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString fieldName = QInputDialog::getText(
        this, QStringLiteral("Удалить поле формы"), QStringLiteral("Имя поля:"),
        QLineEdit::Normal, QString(), &ok);
    if (!ok || fieldName.trimmed().isEmpty()) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить поле формы"), toQString(failure));
        return;
    }
    v8::metadata::FormFieldDelete draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.name = fieldName.trimmed().toStdU16String();
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::removeFormField(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить поле формы"), toQString(failure));
        return;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить поле формы"),
                             QStringLiteral("Не удалось применить изменение:\n%1")
                                 .arg(toQString(failure)));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Из формы «%1» удалено поле «%2»")
                     .arg(formName, fieldName.trimmed()));
}

void MainWindow::moveFieldInFormInDatabase(const QString& catalogName,
                                           const QString& formName, bool up) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString fieldName = QInputDialog::getText(
        this, QStringLiteral("Переставить поле"), QStringLiteral("Имя поля:"),
        QLineEdit::Normal, QString(), &ok);
    if (!ok || fieldName.trimmed().isEmpty()) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переставить поле"), toQString(failure));
        return;
    }
    v8::metadata::FormFieldMove draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.name = fieldName.trimmed().toStdU16String();
    draft.offset = up ? -1 : 1;
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::moveFormField(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переставить поле"), toQString(failure));
        return;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переставить поле"),
                             QStringLiteral("Не удалось применить изменение:\n%1")
                                 .arg(toQString(failure)));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Поле «%1» перемещено %2")
                     .arg(fieldName.trimmed(), up ? QStringLiteral("выше")
                                                  : QStringLiteral("ниже")));
}

bool MainWindow::writeFieldToGroupInDatabase(const QString& catalogName,
                                             const QString& formName, const QString& field,
                                             const QString& group, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    if (field.trimmed().isEmpty() || group.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите поле и группу или страницу.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::FormFieldGroupMove draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.field = field.trimmed().toStdU16String();
    draft.group = group.trimmed().toStdU16String();
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::moveFormFieldToGroup(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось применить изменение:\n%1")
                         .arg(toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    refreshOpenFormView(result.uuid, formName, toQString(draft.field));
    appendOutput(QStringLiteral("Поле «%1» помещено в «%2»")
                     .arg(toQString(draft.field), toQString(draft.group)));
    return true;
}

bool MainWindow::moveFormFieldToGroupByName(const QString& objectName, const QString& formName,
                                            const QString& field, const QString& group) {
    if (cfReader_ != nullptr && isExternalConfiguration(cfReader_->configuration())) {
        QString error;
        if (!writeFieldToGroupInExternal(formName, field, group, &error)) {
            appendOutput(QStringLiteral("Не удалось перенести поле «%1»: %2")
                             .arg(field, error));
            qWarning("v8designer: поле «%s» формы «%s» не перенесено в «%s»: %s",
                     qUtf8Printable(field), qUtf8Printable(formName),
                     qUtf8Printable(group), qUtf8Printable(error));
            return false;
        }
        return true;
    }
    QString error;
    if (!writeFieldToGroupInDatabase(objectName, formName, field, group, &error)) {
        appendOutput(QStringLiteral("Не удалось перенести поле «%1»: %2").arg(field, error));
        qWarning("v8designer: поле «%s» формы «%s» не перенесено в «%s»: %s",
                 qUtf8Printable(field), qUtf8Printable(formName), qUtf8Printable(group),
                 qUtf8Printable(error));
        return false;
    }
    return true;
}

bool MainWindow::moveFormFieldOutOfGroupByName(const QString& objectName,
                                                const QString& formName, const QString& field,
                                                const QString& group) {
    if (cfReader_ != nullptr && isExternalConfiguration(cfReader_->configuration())) {
        QString error;
        if (!writeFieldOutOfGroupInExternal(formName, field, group, &error)) {
            appendOutput(QStringLiteral("Не удалось вернуть поле «%1»: %2")
                             .arg(field, error));
            qWarning("v8designer: поле «%s» формы «%s» не возвращено на верхний уровень: %s",
                     qUtf8Printable(field), qUtf8Printable(formName),
                     qUtf8Printable(error));
            return false;
        }
        return true;
    }
    QString error;
    if (!writeFieldOutOfGroupInDatabase(objectName, formName, field, group, &error)) {
        appendOutput(QStringLiteral("Не удалось вернуть поле «%1»: %2").arg(field, error));
        qWarning("v8designer: поле «%s» формы «%s» не возвращено на верхний уровень: %s",
                 qUtf8Printable(field), qUtf8Printable(formName), qUtf8Printable(error));
        return false;
    }
    return true;
}

bool MainWindow::moveFormFieldInGroupByName(const QString& objectName, const QString& formName,
                                            const QString& group, const QString& field, bool up) {
    if (cfReader_ != nullptr && isExternalConfiguration(cfReader_->configuration())) {
        QString error;
        if (!writeFieldOrderInExternal(formName, group, field, up, &error)) {
            appendOutput(QStringLiteral("Не удалось переставить поле «%1»: %2")
                             .arg(field, error));
            qWarning("v8designer: поле «%s» формы «%s» не переставлено в «%s»: %s",
                     qUtf8Printable(field), qUtf8Printable(formName),
                     qUtf8Printable(group), qUtf8Printable(error));
            return false;
        }
        return true;
    }
    QString error;
    if (!writeFieldOrderInDatabase(objectName, formName, group, field, up, &error)) {
        appendOutput(QStringLiteral("Не удалось переставить поле «%1»: %2").arg(field, error));
        qWarning("v8designer: поле «%s» формы «%s» не переставлено в «%s»: %s",
                 qUtf8Printable(field), qUtf8Printable(formName), qUtf8Printable(group),
                 qUtf8Printable(error));
        return false;
    }
    return true;
}

void MainWindow::moveFieldToGroupInDatabase(const QString& catalogName,
                                            const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString fieldName = QInputDialog::getText(
        this, QStringLiteral("Поле в группу"), QStringLiteral("Имя поля:"),
        QLineEdit::Normal, QString(), &ok);
    if (!ok || fieldName.trimmed().isEmpty()) {
        return;
    }
    const QString groupName = QInputDialog::getText(
        this, QStringLiteral("Поле в группу"), QStringLiteral("Имя группы или страницы:"),
        QLineEdit::Normal, QStringLiteral("Группа1"), &ok);
    if (!ok || groupName.trimmed().isEmpty()) {
        return;
    }
    QString error;
    if (!writeFieldToGroupInDatabase(catalogName, formName, fieldName, groupName, &error)) {
        QMessageBox::warning(this, QStringLiteral("Поле в группу"), error);
    }
}

void MainWindow::moveFieldInGroupInDatabase(const QString& catalogName,
                                            const QString& formName, bool up) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString groupName = QInputDialog::getText(
        this, QStringLiteral("Переставить поле в группе"),
        QStringLiteral("Группа или страница:"), QLineEdit::Normal,
        QStringLiteral("Группа1"), &ok);
    if (!ok || groupName.trimmed().isEmpty()) {
        return;
    }
    const QString fieldName = QInputDialog::getText(
        this, QStringLiteral("Переставить поле в группе"), QStringLiteral("Имя поля:"),
        QLineEdit::Normal, QString(), &ok);
    if (!ok || fieldName.trimmed().isEmpty()) {
        return;
    }
    QString error;
    if (!writeFieldOrderInDatabase(catalogName, formName, groupName, fieldName, up, &error)) {
        QMessageBox::warning(this, QStringLiteral("Переставить поле в группе"), error);
    }
}

void MainWindow::moveFieldOutOfGroupInDatabase(const QString& catalogName,
                                              const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString fieldName = QInputDialog::getText(
        this, QStringLiteral("Поле из группы"), QStringLiteral("Имя поля:"),
        QLineEdit::Normal, QString(), &ok);
    if (!ok || fieldName.trimmed().isEmpty()) {
        return;
    }
    const QString groupName = QInputDialog::getText(
        this, QStringLiteral("Поле из группы"),
        QStringLiteral("Группа или страница (можно не заполнять):"), QLineEdit::Normal,
        QString(), &ok);
    if (!ok) {
        return;
    }
    QString error;
    if (!writeFieldOutOfGroupInDatabase(catalogName, formName, fieldName, groupName, &error)) {
        QMessageBox::warning(this, QStringLiteral("Поле из группы"), error);
    }
}

bool MainWindow::writeFieldOutOfGroupInDatabase(const QString& catalogName,
                                                const QString& formName, const QString& field,
                                                const QString& group, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    if (field.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите поле.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::FormFieldGroupOut draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.field = field.trimmed().toStdU16String();
    draft.group = group.trimmed().toStdU16String();
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::moveFormFieldOutOfGroup(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось применить изменение:\n%1")
                         .arg(toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    refreshOpenFormView(result.uuid, formName, toQString(draft.field));
    if (draft.group.empty()) {
        appendOutput(QStringLiteral("Поле «%1» возвращено на верхний уровень формы")
                         .arg(toQString(draft.field)));
    } else {
        appendOutput(QStringLiteral("Поле «%1» возвращено из «%2» на верхний уровень формы")
                         .arg(toQString(draft.field), toQString(draft.group)));
    }
    return true;
}

bool MainWindow::writeFieldOrderInDatabase(const QString& catalogName,
                                           const QString& formName, const QString& group,
                                           const QString& field, bool up, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    if (group.trimmed().isEmpty() || field.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите группу или страницу и поле.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::FormFieldGroupReorder draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.group = group.trimmed().toStdU16String();
    draft.field = field.trimmed().toStdU16String();
    draft.offset = up ? -1 : 1;
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::moveFormFieldInGroup(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось применить изменение:\n%1")
                         .arg(toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    refreshOpenFormView(result.uuid, formName, toQString(draft.field));
    appendOutput(QStringLiteral("Поле «%1» перемещено %2 в «%3»")
                     .arg(toQString(draft.field),
                          up ? QStringLiteral("выше") : QStringLiteral("ниже"),
                          toQString(draft.group)));
    return true;
}

void MainWindow::renameGroupInDatabase(const QString& catalogName,
                                        const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString groupName = QInputDialog::getText(
        this, QStringLiteral("Переименовать группу"), QStringLiteral("Имя группы:"),
        QLineEdit::Normal, QStringLiteral("Группа1"), &ok);
    if (!ok || groupName.trimmed().isEmpty()) {
        return;
    }
    const QString newName = QInputDialog::getText(
        this, QStringLiteral("Переименовать группу"), QStringLiteral("Новое имя группы:"),
        QLineEdit::Normal, groupName.trimmed(), &ok);
    if (!ok || newName.trimmed().isEmpty()) {
        return;
    }
    const QString title = QInputDialog::getText(
        this, QStringLiteral("Переименовать группу"), QStringLiteral("Заголовок:"),
        QLineEdit::Normal, QString(), &ok);
    if (!ok) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переименовать группу"), toQString(failure));
        return;
    }
    v8::metadata::FormGroupUpdate draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.name = groupName.trimmed().toStdU16String();
    draft.newName = newName.trimmed().toStdU16String();
    draft.title = title.toStdU16String();
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::updateFormGroup(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переименовать группу"), toQString(failure));
        return;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переименовать группу"),
                             QStringLiteral("Не удалось применить изменение:\n%1")
                                 .arg(toQString(failure)));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Группа «%1» переименована в «%2»")
                     .arg(groupName.trimmed(), newName.trimmed()));
}

void MainWindow::deleteGroupInDatabase(const QString& catalogName,
                                       const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString groupName = QInputDialog::getText(
        this, QStringLiteral("Удалить группу"), QStringLiteral("Имя группы:"),
        QLineEdit::Normal, QStringLiteral("Группа1"), &ok);
    if (!ok || groupName.trimmed().isEmpty()) {
        return;
    }
    if (QMessageBox::question(
            this, QStringLiteral("Удалить группу"),
            QStringLiteral("Удалить группу «%1» формы «%2»?")
                .arg(groupName.trimmed(), formName)) != QMessageBox::Yes) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить группу"), toQString(failure));
        return;
    }
    v8::metadata::FormGroupDelete draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.name = groupName.trimmed().toStdU16String();
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::removeFormGroup(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить группу"), toQString(failure));
        return;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить группу"),
                             QStringLiteral("Не удалось применить изменение:\n%1")
                                 .arg(toQString(failure)));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Группа «%1» удалена").arg(groupName.trimmed()));
}

void MainWindow::editFieldInFormDatabase(const QString& catalogName,
                                         const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString fieldName = QInputDialog::getText(
        this, QStringLiteral("Свойства поля"), QStringLiteral("Имя поля:"),
        QLineEdit::Normal, QString(), &ok);
    if (!ok || fieldName.trimmed().isEmpty()) {
        return;
    }
    const QString title = QInputDialog::getText(
        this, QStringLiteral("Свойства поля"), QStringLiteral("Заголовок:"),
        QLineEdit::Normal, QString(), &ok);
    if (!ok) {
        return;
    }
    const QString visibleText = QInputDialog::getText(
        this, QStringLiteral("Свойства поля"), QStringLiteral("Видимость (true/false):"),
        QLineEdit::Normal, QStringLiteral("true"), &ok);
    if (!ok || (visibleText != QStringLiteral("true") && visibleText != QStringLiteral("false"))) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Свойства поля"), toQString(failure));
        return;
    }
    v8::metadata::FormFieldUpdate draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.name = fieldName.trimmed().toStdU16String();
    draft.title = title.toStdU16String();
    draft.updateTitle = true;
    draft.visible = visibleText == QStringLiteral("true");
    draft.updateVisible = true;
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::updateFormField(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Свойства поля"), toQString(failure));
        return;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Свойства поля"),
                             QStringLiteral("Не удалось применить изменение:\n%1")
                                 .arg(toQString(failure)));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Свойства поля «%1» изменены").arg(fieldName.trimmed()));
}

void MainWindow::addGroupToFormInDatabase(const QString& catalogName,
                                          const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Добавить группу"), QStringLiteral("Имя группы:"),
        QLineEdit::Normal, QStringLiteral("Группа1"), &ok);
    if (!ok || name.trimmed().isEmpty()) {
        return;
    }
    const QString title = QInputDialog::getText(
        this, QStringLiteral("Добавить группу"), QStringLiteral("Заголовок:"),
        QLineEdit::Normal, name.trimmed(), &ok);
    if (!ok) {
        return;
    }
    // Ориентация группы (ADR-0184): по умолчанию вертикальная — так же, как у
    // группы, созданной в Конфигураторе.  Остальные свойства (поведение,
    // оформление, показ заголовка, свёрнутость) правятся в инспекторе свойств.
    const QString orientations[4] = {
        QStringLiteral("Вертикальная"), QStringLiteral("Горизонтальная"),
        QStringLiteral("Всегда горизонтальная"),
        QStringLiteral("Горизонтальная при возможности")};
    const QString orientationLabel = QInputDialog::getItem(
        this, QStringLiteral("Добавить группу"), QStringLiteral("Ориентация:"),
        {orientations[0], orientations[1], orientations[2], orientations[3]}, 0,
        false, &ok);
    if (!ok) {
        return;
    }
    const int orientation =
        orientationLabel == orientations[3]
            ? 3
            : (orientationLabel == orientations[2] ? 2
                                                   : (orientationLabel == orientations[1] ? 1 : 0));
    QString writeError;
    if (!writeGroupToFormInDatabase(catalogName, formName, name, title, orientation, -1, -1,
                                    -1, -1, &writeError)) {
        QMessageBox::warning(this, QStringLiteral("Добавить группу"), writeError);
    }
}

bool MainWindow::writeGroupToFormInDatabase(const QString& catalogName, const QString& formName,
                                            const QString& name, const QString& title,
                                            int orientation, int behavior, int representation,
                                            int showTitle, int collapsed, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    if (name.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите имя группы.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::FormGroupDraft draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.name = name.trimmed().toStdU16String();
    draft.title = title.toStdU16String();
    draft.orientation = orientation;
    draft.behavior = behavior;
    draft.representation = representation;
    draft.showTitle = showTitle;
    draft.collapsed = collapsed;
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::addFormGroup(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось применить изменение:\n%1").arg(toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    refreshOpenFormView(result.uuid, formName, name.trimmed());
    appendOutput(QStringLiteral("В форму «%1» добавлена группа «%2»")
                     .arg(formName, name.trimmed()));
    return true;
}

bool MainWindow::addFormGroupByName(const QString& objectName, const QString& formName,
                                    const QString& groupName, const QString& title,
                                    int orientation) {
    if (cfReader_ != nullptr && isExternalConfiguration(cfReader_->configuration())) {
        QString error;
        if (!writeGroupToFormInExternal(formName, groupName, title, orientation, -1, -1, -1,
                                        -1, &error)) {
            appendOutput(error);
            return false;
        }
        return true;
    }
    QString error;
    if (!writeGroupToFormInDatabase(objectName, formName, groupName, title, orientation, -1,
                                    -1, -1, -1, &error)) {
        appendOutput(error);
        return false;
    }
    return true;
}

void MainWindow::addButtonToFormInDatabase(const QString& catalogName,
                                           const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Добавить кнопку"), QStringLiteral("Имя кнопки:"),
        QLineEdit::Normal, QStringLiteral("Кнопка1"), &ok);
    if (!ok || name.trimmed().isEmpty()) {
        return;
    }
    const QString title = QInputDialog::getText(
        this, QStringLiteral("Добавить кнопку"),
        QStringLiteral("Заголовок (пусто — имя кнопки):"), QLineEdit::Normal,
        name.trimmed(), &ok);
    if (!ok) {
        return;
    }
    const QString command = QInputDialog::getText(
        this, QStringLiteral("Добавить кнопку"),
        QStringLiteral("Команда формы (пусто — «%1Команда»):").arg(name.trimmed()),
        QLineEdit::Normal, QString(), &ok);
    if (!ok) {
        return;
    }
    const QString action = QInputDialog::getText(
        this, QStringLiteral("Добавить кнопку"),
        QStringLiteral("Обработчик в модуле формы (пусто — имя команды):"),
        QLineEdit::Normal, QString(), &ok);
    if (!ok) {
        return;
    }
    QString writeError;
    if (!writeButtonToFormInDatabase(catalogName, formName, name, title, command, action,
                                     QString(), &writeError)) {
        QMessageBox::warning(this, QStringLiteral("Добавить кнопку"), writeError);
    }
}

bool MainWindow::writeButtonToFormInDatabase(const QString& catalogName,
                                             const QString& formName, const QString& name,
                                             const QString& title, const QString& command,
                                             const QString& action, const QString& container,
                                             QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    if (name.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите имя кнопки.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::FormButtonDraft draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.name = name.trimmed().toStdU16String();
    draft.title = title.trimmed().toStdU16String();
    draft.command = command.trimmed().toStdU16String();
    draft.action = action.trimmed().toStdU16String();
    draft.group = container.trimmed().toStdU16String();
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::addFormButton(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось применить изменение:\n%1")
                         .arg(toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    refreshOpenFormView(result.uuid, formName, toQString(draft.name));
    appendOutput(QStringLiteral("В форму «%1» добавлена кнопка «%2»")
                     .arg(formName, toQString(draft.name)));
    return true;
}

bool MainWindow::writeDecorationToFormInDatabase(const QString& catalogName,
                                                 const QString& formName, const QString& name,
                                                 const QString& title, const QString& container,
                                                 QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    if (name.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите имя надписи.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::FormDecorationDraft draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.name = name.trimmed().toStdU16String();
    draft.title = title.trimmed().toStdU16String();
    draft.group = container.trimmed().toStdU16String();
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::addFormDecoration(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось применить изменение:\n%1")
                         .arg(toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    refreshOpenFormView(result.uuid, formName, toQString(draft.name));
    appendOutput(QStringLiteral("В форму «%1» добавлена надпись «%2»")
                     .arg(formName, toQString(draft.name)));
    return true;
}

bool MainWindow::writePagesToFormInDatabase(const QString& catalogName, const QString& formName,
                                            const QString& name, const QString& title,
                                            const QString& container, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    if (name.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите имя группы страниц.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::FormPagesDraft draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.name = name.trimmed().toStdU16String();
    draft.title = title.trimmed().toStdU16String();
    draft.group = container.trimmed().toStdU16String();
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::addFormPages(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось применить изменение:\n%1")
                         .arg(toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    refreshOpenFormView(result.uuid, formName, toQString(draft.name));
    appendOutput(QStringLiteral("В форму «%1» добавлены страницы «%2»")
                     .arg(formName, toQString(draft.name)));
    return true;
}

bool MainWindow::writePageToFormInDatabase(const QString& catalogName, const QString& formName,
                                           const QString& pages, const QString& name,
                                           const QString& title, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    if (name.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите имя страницы.");
        }
        return false;
    }
    if (pages.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не указана группа страниц.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::FormPageDraft draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.pages = pages.trimmed().toStdU16String();
    draft.name = name.trimmed().toStdU16String();
    draft.title = title.trimmed().toStdU16String();
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::addFormPage(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось применить изменение:\n%1")
                         .arg(toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    refreshOpenFormView(result.uuid, formName, toQString(draft.name));
    appendOutput(QStringLiteral("В форму «%1» добавлена страница «%2»")
                     .arg(formName, toQString(draft.name)));
    return true;
}

bool MainWindow::removeFormItemFromDatabase(const QString& catalogName,
                                            const QString& formName, const QString& itemName,
                                            QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    if (itemName.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("У элемента нет имени — удалять нечего.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::FormItemDelete draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.name = itemName.trimmed().toStdU16String();
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::removeFormItem(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось применить изменение:\n%1")
                         .arg(toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    // Удалённого элемента в форме больше нет: выделение не восстанавливается.
    refreshOpenFormView(result.uuid, formName, QString());
    appendOutput(QStringLiteral("Из формы «%1» удалён элемент «%2»")
                     .arg(formName, itemName.trimmed()));
    return true;
}

bool MainWindow::moveFormItemInDatabase(const QString& catalogName, const QString& formName,
                                        const QString& itemName, int offset,
                                        QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("База не открыта.");
        }
        return false;
    }
    if (offset == 0 || itemName.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Нечего переставлять.");
        }
        return false;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось определить файл базы.");
        }
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::FormItemMove draft;
    draft.catalog = catalogName.toStdU16String();
    draft.form = formName.toStdU16String();
    draft.name = itemName.trimmed().toStdU16String();
    draft.offset = offset < 0 ? -1 : 1;
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::moveFormItem(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::ApplyResult applied;
    if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = QStringLiteral("Не удалось применить изменение:\n%1")
                         .arg(toQString(failure));
        }
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    // Переставленный элемент остаётся выделенным — как у правки свойств.
    refreshOpenFormView(result.uuid, formName, toQString(draft.name));
    appendOutput(QStringLiteral("Элемент «%1» формы «%2» перемещён %3")
                     .arg(itemName.trimmed(), formName,
                          offset < 0 ? QStringLiteral("выше") : QStringLiteral("ниже")));
    return true;
}

bool MainWindow::addFormButtonByName(const QString& objectName, const QString& formName,
                                     const QString& buttonName, const QString& title,
                                     const QString& command, const QString& action,
                                     const QString& container) {
    if (cfReader_ != nullptr && isExternalConfiguration(cfReader_->configuration())) {
        QString error;
        if (!writeButtonToFormInExternal(formName, buttonName, title, command, action,
                                         container, &error)) {
            appendOutput(QStringLiteral("Не удалось добавить кнопку «%1»: %2")
                             .arg(buttonName, error));
            qWarning("v8designer: кнопка «%s» не добавлена в форму «%s»: %s",
                     qUtf8Printable(buttonName), qUtf8Printable(formName),
                     qUtf8Printable(error));
            return false;
        }
        return true;
    }
    QString error;
    if (!writeButtonToFormInDatabase(objectName, formName, buttonName, title, command, action,
                                     container, &error)) {
        appendOutput(QStringLiteral("Не удалось добавить кнопку «%1»: %2")
                         .arg(buttonName, error));
        qWarning("v8designer: кнопка «%s» не добавлена в форму «%s»: %s",
                 qUtf8Printable(buttonName), qUtf8Printable(formName), qUtf8Printable(error));
        return false;
    }
    return true;
}

bool MainWindow::addFormDecorationByName(const QString& objectName, const QString& formName,
                                         const QString& name, const QString& title,
                                         const QString& container) {
    if (cfReader_ != nullptr && isExternalConfiguration(cfReader_->configuration())) {
        QString error;
        if (!writeDecorationToFormInExternal(formName, name, title, container, &error)) {
            appendOutput(QStringLiteral("Не удалось добавить надпись «%1»: %2")
                             .arg(name, error));
            qWarning("v8designer: надпись «%s» не добавлена в форму «%s»: %s",
                     qUtf8Printable(name), qUtf8Printable(formName),
                     qUtf8Printable(error));
            return false;
        }
        return true;
    }
    QString error;
    if (!writeDecorationToFormInDatabase(objectName, formName, name, title, container, &error)) {
        appendOutput(QStringLiteral("Не удалось добавить надпись «%1»: %2").arg(name, error));
        qWarning("v8designer: надпись «%s» не добавлена в форму «%s»: %s",
                 qUtf8Printable(name), qUtf8Printable(formName), qUtf8Printable(error));
        return false;
    }
    return true;
}

bool MainWindow::addFormPagesByName(const QString& objectName, const QString& formName,
                                    const QString& name, const QString& title,
                                    const QString& container) {
    if (cfReader_ != nullptr && isExternalConfiguration(cfReader_->configuration())) {
        QString error;
        if (!writePagesToFormInExternal(formName, name, title, container, &error)) {
            appendOutput(QStringLiteral("Не удалось добавить страницы «%1»: %2")
                             .arg(name, error));
            qWarning("v8designer: страницы «%s» не добавлены в форму «%s»: %s",
                     qUtf8Printable(name), qUtf8Printable(formName),
                     qUtf8Printable(error));
            return false;
        }
        return true;
    }
    QString error;
    if (!writePagesToFormInDatabase(objectName, formName, name, title, container, &error)) {
        appendOutput(QStringLiteral("Не удалось добавить страницы «%1»: %2").arg(name, error));
        qWarning("v8designer: страницы «%s» не добавлены в форму «%s»: %s",
                 qUtf8Printable(name), qUtf8Printable(formName), qUtf8Printable(error));
        return false;
    }
    return true;
}

bool MainWindow::addFormPageByName(const QString& objectName, const QString& formName,
                                   const QString& pages, const QString& name,
                                   const QString& title) {
    if (cfReader_ != nullptr && isExternalConfiguration(cfReader_->configuration())) {
        QString error;
        if (!writePageToFormInExternal(formName, pages, name, title, &error)) {
            appendOutput(QStringLiteral("Не удалось добавить страницу «%1»: %2")
                             .arg(name, error));
            qWarning("v8designer: страница «%s» не добавлена в форму «%s»: %s",
                     qUtf8Printable(name), qUtf8Printable(formName),
                     qUtf8Printable(error));
            return false;
        }
        return true;
    }
    QString error;
    if (!writePageToFormInDatabase(objectName, formName, pages, name, title, &error)) {
        appendOutput(QStringLiteral("Не удалось добавить страницу «%1»: %2").arg(name, error));
        qWarning("v8designer: страница «%s» не добавлена в форму «%s»: %s",
                 qUtf8Printable(name), qUtf8Printable(formName), qUtf8Printable(error));
        return false;
    }
    return true;
}

bool MainWindow::removeFormItemByName(const QString& objectName, const QString& formName,
                                      const QString& itemName) {
    if (cfReader_ != nullptr && isExternalConfiguration(cfReader_->configuration())) {
        QString error;
        if (!removeFormItemFromExternal(formName, itemName, &error)) {
            appendOutput(QStringLiteral("Не удалось удалить элемент «%1»: %2")
                             .arg(itemName, error));
            qWarning("v8designer: элемент «%s» не удалён из формы «%s»: %s",
                     qUtf8Printable(itemName), qUtf8Printable(formName),
                     qUtf8Printable(error));
            return false;
        }
        return true;
    }
    QString error;
    if (!removeFormItemFromDatabase(objectName, formName, itemName, &error)) {
        appendOutput(QStringLiteral("Не удалось удалить элемент «%1»: %2").arg(itemName, error));
        qWarning("v8designer: элемент «%s» не удалён из формы «%s»: %s",
                 qUtf8Printable(itemName), qUtf8Printable(formName), qUtf8Printable(error));
        return false;
    }
    return true;
}

bool MainWindow::moveFormItemByName(const QString& objectName, const QString& formName,
                                    const QString& itemName, bool up) {
    if (cfReader_ != nullptr && isExternalConfiguration(cfReader_->configuration())) {
        QString error;
        if (!moveFormItemFromExternal(formName, itemName, up ? -1 : 1, &error)) {
            appendOutput(QStringLiteral("Не удалось переставить элемент «%1»: %2")
                             .arg(itemName, error));
            qWarning("v8designer: элемент «%s» формы «%s» не переставлен: %s",
                     qUtf8Printable(itemName), qUtf8Printable(formName),
                     qUtf8Printable(error));
            return false;
        }
        return true;
    }
    QString error;
    if (!moveFormItemInDatabase(objectName, formName, itemName, up ? -1 : 1, &error)) {
        appendOutput(QStringLiteral("Не удалось переставить элемент «%1»: %2")
                         .arg(itemName, error));
        qWarning("v8designer: элемент «%s» формы «%s» не переставлен: %s",
                 qUtf8Printable(itemName), qUtf8Printable(formName), qUtf8Printable(error));
        return false;
    }
    return true;
}

void MainWindow::addFormElementsMenu(QMenu& menu, const QString& catalogName,
                                     const QString& formName) {
    QAction* addField = menu.addAction(QStringLiteral("Добавить поле…"));
    connect(addField, &QAction::triggered, this, [this, catalogName, formName] {
        addFieldToFormInDatabase(catalogName, formName);
    });
    QAction* removeField = menu.addAction(QStringLiteral("Удалить поле…"));
    connect(removeField, &QAction::triggered, this, [this, catalogName, formName] {
        removeFieldFromFormInDatabase(catalogName, formName);
    });
    QAction* addGroup = menu.addAction(QStringLiteral("Добавить группу…"));
    connect(addGroup, &QAction::triggered, this, [this, catalogName, formName] {
        addGroupToFormInDatabase(catalogName, formName);
    });
    QAction* addButton = menu.addAction(QStringLiteral("Добавить кнопку…"));
    connect(addButton, &QAction::triggered, this, [this, catalogName, formName] {
        addButtonToFormInDatabase(catalogName, formName);
    });
    QAction* renameGroup = menu.addAction(QStringLiteral("Переименовать группу…"));
    connect(renameGroup, &QAction::triggered, this, [this, catalogName, formName] {
        renameGroupInDatabase(catalogName, formName);
    });
    QAction* deleteGroup = menu.addAction(QStringLiteral("Удалить группу…"));
    connect(deleteGroup, &QAction::triggered, this, [this, catalogName, formName] {
        deleteGroupInDatabase(catalogName, formName);
    });
    QAction* moveToGroup = menu.addAction(QStringLiteral("Поле в группу…"));
    connect(moveToGroup, &QAction::triggered, this, [this, catalogName, formName] {
        moveFieldToGroupInDatabase(catalogName, formName);
    });
    QAction* groupUp = menu.addAction(QStringLiteral("Поле в группе выше…"));
    connect(groupUp, &QAction::triggered, this, [this, catalogName, formName] {
        moveFieldInGroupInDatabase(catalogName, formName, true);
    });
    QAction* groupDown = menu.addAction(QStringLiteral("Поле в группе ниже…"));
    connect(groupDown, &QAction::triggered, this, [this, catalogName, formName] {
        moveFieldInGroupInDatabase(catalogName, formName, false);
    });
    QAction* moveOutOfGroup = menu.addAction(QStringLiteral("Поле из группы…"));
    connect(moveOutOfGroup, &QAction::triggered, this, [this, catalogName, formName] {
        moveFieldOutOfGroupInDatabase(catalogName, formName);
    });
    QAction* editField = menu.addAction(QStringLiteral("Свойства поля…"));
    connect(editField, &QAction::triggered, this, [this, catalogName, formName] {
        editFieldInFormDatabase(catalogName, formName);
    });
    QAction* moveUp = menu.addAction(QStringLiteral("Поле выше…"));
    connect(moveUp, &QAction::triggered, this, [this, catalogName, formName] {
        moveFieldInFormInDatabase(catalogName, formName, true);
    });
    QAction* moveDown = menu.addAction(QStringLiteral("Поле ниже…"));
    connect(moveDown, &QAction::triggered, this, [this, catalogName, formName] {
        moveFieldInFormInDatabase(catalogName, formName, false);
    });
}

void MainWindow::renameFormInDatabase(const QString& catalogName, const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString newName = QInputDialog::getText(
        this, QStringLiteral("Переименовать форму"), QStringLiteral("Новое имя формы:"),
        QLineEdit::Normal, formName, &ok);
    if (!ok || newName.trimmed().isEmpty() || newName.trimmed() == formName) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переименовать форму"), toQString(failure));
        return;
    }
    v8::metadata::FormUpdate update;
    update.catalog = catalogName.toStdU16String();
    update.name = formName.toStdU16String();
    update.newName = newName.trimmed().toStdU16String();
    update.updateSynonym = false;
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::updateForm(*editor, update, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переименовать форму"), toQString(failure));
        return;
    }
    if (!editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переименовать форму"), toQString(failure));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Форма «%1» переименована в «%2»").arg(formName, newName.trimmed()));
}

void MainWindow::deleteFormInDatabase(const QString& catalogName, const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    if (QMessageBox::question(
            this, QStringLiteral("Удалить форму"),
            QStringLiteral("Удалить форму «%1» справочника «%2»?").arg(formName, catalogName)) !=
        QMessageBox::Yes) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить форму"), toQString(failure));
        return;
    }
    v8::metadata::FormDeleteResult result;
    if (!v8::metadata::removeForm(*editor, catalogName.toStdU16String(),
                                  formName.toStdU16String(), &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить форму"), toQString(failure));
        return;
    }
    if (!editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить форму"), toQString(failure));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Форма «%1» удалена").arg(formName));
}

void MainWindow::createFormInDatabase(const QString& catalogName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    FormCreateDialog dialog(catalogName, true, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        QMessageBox::warning(this, QStringLiteral("Создать форму в базе"),
                             QStringLiteral("Не удалось определить файл базы."));
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Создать форму в базе"),
                             toQString(failure));
        return;
    }
    v8::metadata::FormDraft draft;
    draft.catalog = catalogName.toStdU16String();
    draft.name = dialog.formName().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.sourceForm = dialog.sourceForm().toStdU16String();
    v8::metadata::FormWriteResult result;
    if (!v8::metadata::addEmptyForm(*editor, draft, &result, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Создать форму в базе"),
                             toQString(failure));
        return;
    }
    if (!editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Создать форму в базе"),
                             toQString(failure));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Форма «%1» справочника «%2» создана%3")
                     .arg(dialog.formName(), catalogName,
                          dialog.applyImmediately()
                              ? QStringLiteral(" и применена в базе")
                              : QStringLiteral(" в CONFIGSAVE")));
    statusBar()->showMessage(QStringLiteral("Форма создана: %1").arg(dialog.formName()),
                             8000);
}

void MainWindow::createExchangePlanForm(const QString& planName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    FormCreateDialog dialog(planName, true, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        QMessageBox::warning(this, QStringLiteral("Создать форму в базе"),
                             QStringLiteral("Не удалось определить файл базы."));
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Создать форму в базе"),
                             toQString(failure));
        return;
    }
    v8::metadata::ExchangePlanFormDraft draft;
    draft.plan = planName.toStdU16String();
    draft.name = dialog.formName().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.sourceForm = dialog.sourceForm().toStdU16String();
    std::u16string uuid;
    if (!v8::metadata::addExchangePlanForm(*editor, draft, &uuid, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Создать форму в базе"),
                             toQString(failure));
        return;
    }
    if (!editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Создать форму в базе"),
                             toQString(failure));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Форма «%1» плана обмена «%2» создана и применена без платформы")
                     .arg(dialog.formName(), planName));
    statusBar()->showMessage(QStringLiteral("Форма создана: %1").arg(dialog.formName()),
                             8000);
}

void MainWindow::renameExchangePlanForm(const QString& planName, const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString newName = QInputDialog::getText(
        this, QStringLiteral("Переименовать форму"), QStringLiteral("Новое имя формы:"),
        QLineEdit::Normal, formName, &ok);
    if (!ok || newName.trimmed().isEmpty() || newName.trimmed() == formName) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переименовать форму"), toQString(failure));
        return;
    }
    v8::metadata::ExchangePlanFormUpdate update;
    update.plan = planName.toStdU16String();
    update.name = formName.toStdU16String();
    update.newName = newName.trimmed().toStdU16String();
    update.updateSynonym = false;
    // Писатель применяет конфигурацию сам (ADR-0094): повторное применение
    // пустой CONFIGSAVE возвращало ошибку, и меню формы не работало.
    if (!v8::metadata::updateExchangePlanForm(*editor, update, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переименовать форму"), toQString(failure));
        return;
    }
    if (!editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переименовать форму"), toQString(failure));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Форма «%1» плана обмена «%2» переименована в «%3»")
                     .arg(formName, planName, newName.trimmed()));
}

void MainWindow::deleteExchangePlanForm(const QString& planName, const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    if (QMessageBox::question(this, QStringLiteral("Удалить форму"),
                              QStringLiteral("Удалить форму «%1» плана обмена «%2»?")
                                  .arg(formName, planName)) != QMessageBox::Yes) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить форму"), toQString(failure));
        return;
    }
    if (!v8::metadata::removeExchangePlanForm(*editor, planName.toStdU16String(),
                                              formName.toStdU16String(), &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить форму"), toQString(failure));
        return;
    }
    // Писатель применяет конфигурацию сам (ADR-0094): повторное применение
    // пустой CONFIGSAVE возвращало ошибку.
    if (!editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить форму"), toQString(failure));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Форма «%1» плана обмена «%2» удалена").arg(formName, planName));
}

void MainWindow::createDocumentFormInDatabase(const QString& documentName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    FormCreateDialog dialog(documentName, true, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        QMessageBox::warning(this, QStringLiteral("Создать форму в базе"),
                             QStringLiteral("Не удалось определить файл базы."));
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Создать форму в базе"),
                             toQString(failure));
        return;
    }
    v8::metadata::DocumentFormDraft draft;
    draft.document = documentName.toStdU16String();
    draft.name = dialog.formName().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.sourceForm = dialog.sourceForm().toStdU16String();
    std::u16string formUuid;
    if (!v8::metadata::addDocumentForm(*editor, draft, &formUuid, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Создать форму в базе"),
                             toQString(failure));
        return;
    }
    if (!editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Создать форму в базе"),
                             toQString(failure));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Форма «%1» документа «%2» создана и применена без платформы")
                     .arg(dialog.formName(), documentName));
    statusBar()->showMessage(QStringLiteral("Форма создана: %1").arg(dialog.formName()),
                             8000);
}

void MainWindow::createDocumentFormFromDump(const QString& documentName) {
    FormCreateDialog dialog(documentName, false, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    v8::form::FormDumpCreateResult result;
#if defined(_WIN32)
    const std::filesystem::path dump(dialog.dumpPath().toStdWString());
#else
    const std::filesystem::path dump = std::filesystem::u8path(dialog.dumpPath().toStdString());
#endif
    if (!v8::form::createFormInDump(dump, v8::form::FormOwnerKind::Document,
                                    documentName.toStdU16String(),
                                    dialog.formName().toStdU16String(),
                                    dialog.synonym().toStdU16String(), &result)) {
        QMessageBox::warning(
            this, QStringLiteral("Создать форму"),
            QStringLiteral("Не удалось создать форму:\n%1")
                .arg(QString::fromStdString(result.error)));
        return;
    }
    const QString formPath = QString::fromStdString(result.formXmlPath);
    statusBar()->showMessage(QStringLiteral("Форма создана: %1").arg(formPath), 8000);
    if (QMessageBox::question(
            this, QStringLiteral("Создать форму"),
            QStringLiteral("Форма создана в выгрузке:\n%1\n\nОткрыть её в редакторе?")
                .arg(formPath)) == QMessageBox::Yes) {
        openFormXmlFile(formPath, -1, QString(), QString(), false);
    }
}

void MainWindow::renameDocumentForm(const QString& documentName, const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString newName = QInputDialog::getText(
        this, QStringLiteral("Переименовать форму"), QStringLiteral("Новое имя формы:"),
        QLineEdit::Normal, formName, &ok);
    if (!ok || newName.trimmed().isEmpty() || newName.trimmed() == formName) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переименовать форму"), toQString(failure));
        return;
    }
    v8::metadata::DocumentFormUpdate update;
    update.document = documentName.toStdU16String();
    update.name = formName.toStdU16String();
    update.newName = newName.trimmed().toStdU16String();
    update.updateSynonym = false;
    // Писатель применяет конфигурацию сам: документ не зависит от платформы.
    if (!v8::metadata::updateDocumentForm(*editor, update, &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переименовать форму"), toQString(failure));
        return;
    }
    if (!editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Переименовать форму"), toQString(failure));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Форма «%1» документа «%2» переименована в «%3»")
                     .arg(formName, documentName, newName.trimmed()));
}

void MainWindow::deleteDocumentForm(const QString& documentName, const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    if (QMessageBox::question(this, QStringLiteral("Удалить форму"),
                              QStringLiteral("Удалить форму «%1» документа «%2»?")
                                  .arg(formName, documentName)) != QMessageBox::Yes) {
        return;
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить форму"), toQString(failure));
        return;
    }
    if (!v8::metadata::removeDocumentForm(*editor, documentName.toStdU16String(),
                                          formName.toStdU16String(), &failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить форму"), toQString(failure));
        return;
    }
    if (!editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        QMessageBox::warning(this, QStringLiteral("Удалить форму"), toQString(failure));
        return;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Форма «%1» документа «%2» удалена").arg(formName, documentName));
}

void MainWindow::createFormFromDump(const QString& catalogName) {
    FormCreateDialog dialog(catalogName, false, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    v8::form::FormDumpCreateResult result;
#if defined(_WIN32)
    const std::filesystem::path dump(dialog.dumpPath().toStdWString());
#else
    const std::filesystem::path dump = std::filesystem::u8path(dialog.dumpPath().toStdString());
#endif
    if (!v8::form::createFormInDump(dump, catalogName.toStdU16String(),
                                    dialog.formName().toStdU16String(),
                                    dialog.synonym().toStdU16String(), &result)) {
        QMessageBox::warning(
            this, QStringLiteral("Создать форму"),
            QStringLiteral("Не удалось создать форму:\n%1")
                .arg(QString::fromStdString(result.error)));
        return;
    }
    const QString formPath = QString::fromStdString(result.formXmlPath);
    statusBar()->showMessage(QStringLiteral("Форма создана: %1").arg(formPath), 8000);
    if (QMessageBox::question(
            this, QStringLiteral("Создать форму"),
            QStringLiteral("Форма создана в выгрузке:\n%1\n\nОткрыть её в редакторе?")
                .arg(formPath)) == QMessageBox::Yes) {
        openFormXmlFile(formPath, -1, QString(), QString(), false);
    }
}

/// Корень выгрузки конфигурации для формы
/// `…/Documents/<Объект>/Forms/<Форма>/Ext/form.xml`: поднимаемся до каталога,
/// в котором лежат коллекции выгрузки (`Documents`, `StyleItems`,
/// `CommonForms`).  Пустой путь — форма открыта вне выгрузки.
QString dumpRootForForm(const QString& formPath) {
    QDir dir = QFileInfo(formPath).absoluteDir();
    for (int level = 0; level < 8; ++level) {
        if (!dir.cdUp()) {
            break;
        }
        if (QFileInfo::exists(dir.filePath(QStringLiteral("Documents"))) ||
            QFileInfo::exists(dir.filePath(QStringLiteral("StyleItems"))) ||
            QFileInfo::exists(dir.filePath(QStringLiteral("CommonForms")))) {
            return dir.absolutePath();
        }
    }
    return {};
}

/// Шрифты элементов стиля выгрузки: `StyleItems/<Имя>.xml` → `FontSpec`.
/// `<Font ref="style:ЗаголовкиСтрокШрифт" kind="StyleItem"/>` без них остаётся
/// без начертаний.  В конфигураторской выгрузке элементы стиля лежат прямо в её
/// корне, в проекте EDT — в `ConfigFiles/StyleItems` (ADR-0135).
std::vector<std::pair<std::u16string, v8::form::FontSpec>> styleFontsFromDump(
    const QString& root) {
    std::vector<std::pair<std::u16string, v8::form::FontSpec>> fonts;
    if (root.isEmpty()) {
        return fonts;
    }
    QStringList bases{root};
    const QString configFiles = QDir(root).filePath(QStringLiteral("ConfigFiles"));
    if (QFileInfo::exists(configFiles)) {
        bases << configFiles;
    }
    for (const QString& base : bases) {
        QDir styles(QDir(base).filePath(QStringLiteral("StyleItems")));
        if (!styles.exists()) {
            continue;
        }
        const QFileInfoList files =
            styles.entryInfoList({QStringLiteral("*.xml")}, QDir::Files);
        for (const QFileInfo& file : files) {
            QFile input(file.absoluteFilePath());
            if (!input.open(QIODevice::ReadOnly)) {
                continue;
            }
            std::u16string name;
            v8::form::FontSpec font;
            if (!v8::form::parseStyleItemFontXml(
                    QString::fromUtf8(input.readAll()).toStdU16String(), &name, &font)) {
                continue;
            }
            fonts.emplace_back(std::move(name), font);
        }
        if (!fonts.empty()) {
            break;
        }
    }
    return fonts;
}

/// Картинка общей картинки из выгрузки: файл, названный описателем
/// `Ext/Picture.xml` (`Ext/Picture/Picture.zip` проекта EDT, `Ext/Picture.zip`
/// или `Ext/Picture.gif`), и прежние имена `Ext/Picture.png`,
/// `Ext/Picture.bin`.  Пусто — рядом с формой картинки нет, и рисуется значок
/// палитры.
QPixmap dumpPicturePixmap(const QString& root, const QString& token) {
    const QString prefix = QStringLiteral("CommonPicture.");
    if (root.isEmpty() || !token.startsWith(prefix)) {
        return {};
    }
    const QByteArray image = v8::formui::dumpPictureBytes(root, token.mid(prefix.size()));
    QPixmap pixmap;
    if (!image.isEmpty()) {
        pixmap.loadFromData(image);
    }
    return pixmap;
}
bool MainWindow::openFormXmlFile(const QString& path, int pageIndex,
                                 const QString& itemName,
                                 const QString& titleEdit,
                                 bool saveAfter) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        appendOutput(QStringLiteral("Не удалось открыть XML формы: %1").arg(path));
        return false;
    }
    const QByteArray bytes = file.readAll();
    const QString xml = QString::fromUtf8(bytes);
    v8::form::Form form;
    std::u16string error;
    if (!v8::form::parseFormXml(xml.toStdU16String(), &form, &error)) {
        appendOutput(QStringLiteral("Форма %1 не разобрана: %2").arg(path, toQString(error)));
        return false;
    }
    // Рядом с формой в выгрузке лежит описание объекта конфигурации
    // (`Documents/АвансовыйОтчет.xml`): оттуда приходят синонимы реквизитов
    // («Отклонено», «Цена включает НДС»), тип даты и многострочность
    // комментария (ADR-0127), а также подписи колонок таблиц («Содержание»
    // вместо `ПрочиеРасходыСодержание`).  Для формы без описания объекта шаг
    // пропускается.
    if (const QString descriptor = v8::formui::objectDescriptorForForm(path);
        !descriptor.isEmpty()) {
        QFile metaFile(descriptor);
        if (metaFile.open(QIODevice::ReadOnly)) {
            v8::form::ObjectInfo object;
            std::u16string objectError;
            if (v8::form::parseObjectInfoXml(
                    QString::fromUtf8(metaFile.readAll()).toStdU16String(), &object,
                    &objectError)) {
                v8::form::applyObjectInfo(object, &form);
            }
        }
    }
    // Шрифты элементов стиля лежат в той же выгрузке, что и форма: без них
    // `<Font ref="style:ЗаголовкиСтрокШрифт"/>` остаётся без начертаний.
    v8::form::resolveStyleFonts(styleFontsFromDump(dumpRootForForm(path)), &form);
    QDir directory = QFileInfo(path).dir();
    if (directory.dirName().compare(QStringLiteral("Ext"), Qt::CaseInsensitive) == 0) {
        directory.cdUp();
    }
    const QString title = form.title.empty() ? directory.dirName() : toQString(form.title);
    auto* view = new FormView(tabs_, objectInspector_);
    // Картинки общих картинок 1С лежат в той же выгрузке, что и форма.
    const QString dumpRoot = dumpRootForForm(path);
    view->setPictureResolver([dumpRoot](const std::u16string& reference) {
        return dumpPicturePixmap(dumpRoot, toQString(reference));
    });
    view->setForm(form, title, path);
    view->setSelectionHandler([this] { updateDocumentPanels(); });
    addContentTab(path, title, view);
    if (QMdiSubWindow* sub = tabs_->subWindowFor(view)) {
        sub->showMaximized();
    }
    updateDocumentPanels();
    view->selectFormPage(pageIndex);
    if (!itemName.isEmpty()) {
        // «Форма» — строка дерева структуры, а не элемент выгрузки: панель
        // показывает свойства и события самой формы (ADR-0196).
        if (itemName.compare(QStringLiteral("Форма"), Qt::CaseInsensitive) == 0) {
            view->selectForm();
        } else {
            view->selectFormItem(itemName);
        }
    }
    if (!titleEdit.isEmpty()) {
        const int separator = titleEdit.indexOf(QLatin1Char('='));
        if (separator > 0) {
            view->setFormItemTitle(titleEdit.left(separator),
                                   titleEdit.mid(separator + 1));
        }
    }
    if (saveAfter) {
        view->saveSelectedFormItem();
    }
    return true;
}

bool MainWindow::openTemplateXmlFile(const QString& path) {
    const QString key = QStringLiteral("template-xml:") + QFileInfo(path).absoluteFilePath();
    if (QWidget* existing = contentTabs_.value(key)) {
        tabs_->setCurrentWidget(existing);
        statusBar()->showMessage(QStringLiteral("Открыт макет: ") + path);
        return true;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        appendOutput(QStringLiteral("Не удалось открыть XML макета: %1").arg(path));
        return false;
    }
    const QString xml = QString::fromUtf8(file.readAll());
    v8::mxl::Document document;
    std::vector<std::u16string> warnings;
    std::u16string error;
    if (!v8::mxledit::parseTemplateXml(xml.toStdU16String(), &document, &warnings, &error)) {
        appendOutput(QStringLiteral("Макет %1 не разобран: %2").arg(path, toQString(error)));
        statusBar()->showMessage(QStringLiteral("Макет не открыт: ") + toQString(error), 6000);
        return false;
    }
    const QString title = QFileInfo(path).fileName();
    auto* view = new MxlView(tabs_);
    view->setDocument(document, title, QStringLiteral("XML-выгрузка платформы"));
    addContentTab(key, title + QStringLiteral(" (XML-выгрузка)"), view);
    appendOutput(QStringLiteral("Разобран XML макета %1: строк %2, колонок %3, форматов %4, "
                                "областей %5, объединений %6.")
                     .arg(path)
                     .arg(document.rowCount())
                     .arg(document.maxColumn() + 1)
                     .arg(static_cast<qulonglong>(document.formats.size()))
                     .arg(static_cast<qulonglong>(document.namedAreas.size()))
                     .arg(static_cast<qulonglong>(document.merges.size())));
    for (const std::u16string& warning : warnings) {
        appendOutput(toQString(warning));
    }
    return true;
}

void MainWindow::openFormTab(const QString& title, const QString& elementName,
                             const std::vector<std::uint8_t>& payload,
                             const QString& catalogName, const QString& formName,
                             const v8::form::ObjectInfo* objectInfo,
                             const QString& documentName) {
    // Повторный двойной клик по уже открытой форме только активирует её
    // закладку: заново разбирать 470 КБ тела формы и строить второй
    // FormView незачем, а построение вида внутри обработчика двойного
    // клика раньше доводило Debug-сборку до assert в QList::at.
    if (QWidget* existing = contentTabs_.value(elementName)) {
        tabs_->setCurrentWidget(existing);
        statusBar()->showMessage(QStringLiteral("Открыт: ") + title);
        return;
    }
    v8::form::Form form;
    std::u16string error;
    // Вид владельца нужен разбору путей к данным: стандартные реквизиты в
    // двоичной записи адресованы отрицательными кодами, и имя кода зависит от
    // вида объекта (`-5` у документа — ссылка, у справочника — владелец).
    const std::u16string_view objectKind =
        objectInfo != nullptr ? std::u16string_view(objectInfo->kind)
                              : std::u16string_view();
    if (!v8::form::parseForm(payload, &form, &error, objectKind)) {
        QString hint;
        if (!v8::form::looksLikeForm(payload)) {
            hint = QStringLiteral("\nДанные не похожи на управляемую форму: возможно, это "
                                  "обычная (не управляемая) форма или двоичные данные — "
                                  "такие формы проект пока не показывает.\n");
        }
        showContentMessage(elementName, title + QStringLiteral(" — ошибка"),
                           QStringLiteral("Не удалось разобрать управляемую форму.\n\nЭлемент: %1\n"
                                          "Размер данных: %2 байт.\n%3\n%4")
                               .arg(elementName)
                               .arg(static_cast<qulonglong>(payload.size()))
                               .arg(hint, toQString(error)));
        return;
    }

    // Картинки записаны GUID-ом («CommonPicture.2997e4da-…»): имя знает
    // конфигурация, и командная панель получает пиктограмму команды (ADR-0135).
    v8::form::applyPictureNames(pictureNames_, &form);
    // Шрифт элемента стиля: двоичная форма ссылается на него GUID-ом, а сам
    // элемент стиля лежит в конфигурации текстом.  Без раскрытия надпись
    // рисовалась шрифтом темы, а из выгрузки — своим: у «Поиска документа по
    // QR-коду» «Отсканируйте QR-код…» занимала 249 px против 20, и кнопка
    // уезжала на 289 вместо 60 (ADR-0232).
    if (cfReader_ != nullptr) {
        v8::form::applyStyleNames(styleNames_, &form);
        v8::form::resolveStyleFonts(
            v8::form::styleFontsFromConfiguration(cfReader_->configuration(), *cfReader_),
            &form);
    }

    auto* view = new FormView(tabs_, objectInspector_);
    if (objectInfo != nullptr) {
        view->setObjectInfo(*objectInfo);
    }
    // Внешняя управляемая форма (.epf/.erf): правки пишутся прямо в файл
    // внешними функциями external_object.h, а не в таблицы базы.  Тот же вид
    // FormView получает полный набор обработчиков, что и форма из базы, плюс
    // вкладки «Реквизиты», «Команды» и «Модуль».
    if (cfReader_ != nullptr && isExternalConfiguration(cfReader_->configuration()) &&
        !formName.isEmpty()) {
        view->setFormName(formName);
        view->setExternalEditing(true);
        // Снимок — весь файл .epf/.erf: писатели меняют разные части
        // контейнера, а точная копия возвращает и неразобранные байты.
        // Восстановление перечитывает файл и все открытые вкладки форм.
        const QString historyPath = cfPath_;
        view->setHistoryHandlers(
            [historyPath](QByteArray* bytes, QString* error) {
                QFile file(historyPath);
                if (!file.open(QIODevice::ReadOnly)) {
                    if (error != nullptr) {
                        *error = QStringLiteral("Не удалось прочитать файл для отмены: %1")
                                     .arg(file.errorString());
                    }
                    return false;
                }
                *bytes = file.readAll();
                return true;
            },
            [this, historyPath](const QByteArray& bytes, QString* error) {
                // Reader держит файл открытым (как и перед записью писателей);
                // закрываем его до атомарной замены.
                cfReader_.reset();
                QSaveFile file(historyPath);
                if (!file.open(QIODevice::WriteOnly)) {
                    reloadConfigurationSilently();
                    if (error != nullptr) {
                        *error = QStringLiteral("Не удалось открыть файл для отмены: %1")
                                     .arg(file.errorString());
                    }
                    return false;
                }
                const qint64 written = file.write(bytes);
                if (written != bytes.size() || !file.commit()) {
                    reloadConfigurationSilently();
                    if (error != nullptr) {
                        *error = QStringLiteral("Не удалось восстановить файл: %1")
                                     .arg(file.errorString());
                    }
                    return false;
                }
                reloadConfigurationSilently();
                refreshOpenExternalFormViews();
                return true;
            });
        view->setAddAttributeHandler([this, formName] { addExternalFormAttribute(formName); });
        view->setEditAttributeHandler([this, formName](const QString& name) {
            editExternalFormAttribute(formName, name, true);
        });
        view->setRemoveAttributeHandler([this, formName](const QString& name, QString* error) {
            return removeExternalFormAttribute(formName, name, true, error);
        });
        view->setUseAlwaysHandler(
            [this, formName](const QString& attribute, const QString& column,
                             bool useAlways, QString* error) {
                return setExternalFormAttributeUseAlways(formName, attribute, column,
                                                         useAlways, error);
            });
        view->setAddFieldHandler([this, formName](const QString&) {
            addExternalFormFieldInteractive(formName);
        });
        view->setAddGroupHandler([this, formName](const QString&) {
            addGroupToFormInExternal(formName);
        });
        view->setAddButtonHandler([this, formName](const FormView::NewButton& button) {
            QString error;
            if (!writeButtonToFormInExternal(formName, button.name, button.title,
                                             button.command, button.action, button.container,
                                             &error)) {
                QMessageBox::warning(this, QStringLiteral("Новая кнопка"), error);
            }
        });
        view->setAddDecorationHandler(
            [this, formName](const FormView::NewDecoration& decoration) {
                QString error;
                if (!writeDecorationToFormInExternal(formName, decoration.name,
                                                     decoration.title, decoration.container,
                                                     &error)) {
                    QMessageBox::warning(this, QStringLiteral("Новая надпись"), error);
                }
            });
        view->setAddPagesHandler(
            [this, formName](const FormView::NewPages& pages) {
                QString error;
                if (!writePagesToFormInExternal(formName, pages.name, pages.title,
                                                pages.container, &error)) {
                    QMessageBox::warning(this, QStringLiteral("Новые страницы"), error);
                }
            });
        view->setAddPageHandler([this, formName](const FormView::NewPage& page) {
            QString error;
            if (!writePageToFormInExternal(formName, page.pages, page.name, page.title,
                                           &error)) {
                QMessageBox::warning(this, QStringLiteral("Новая страница"), error);
            }
        });
        view->setRemoveItemHandler(
            [this, formName](const QString& item, QString* error) {
                return removeFormItemFromExternal(formName, item, error);
            });
        view->setMoveItemHandler(
            [this, formName](const QString& item, int offset, QString* error) {
                return moveFormItemFromExternal(formName, item, offset, error);
            });
        view->setMoveFieldToGroupHandler(
            [this, formName](const QString& field, const QString& group, QString* error) {
                return writeFieldToGroupInExternal(formName, field, group, error);
            });
        view->setMoveFieldOutOfGroupHandler(
            [this, formName](const QString& field, const QString& group, QString* error) {
                return writeFieldOutOfGroupInExternal(formName, field, group, error);
            });
        view->setMoveFieldInGroupHandler(
            [this, formName](const QString& field, const QString& group, bool up,
                             QString* error) {
                return writeFieldOrderInExternal(formName, group, field, up, error);
            });
        view->setSaveItemHandler([this, formName](const v8::form::Item& item,
                                                  bool eventsChanged, QString* error) {
            return updateFormItemInExternal(formName, item, eventsChanged, error);
        });
        view->setSaveFormSettingsHandler(
            [this, formName](const v8::form::Form& form, bool headerChanged,
                             bool eventsChanged, QString* error) {
                return updateFormSettingsInExternal(formName, form, headerChanged,
                                                    eventsChanged, error);
            });
        view->setAddCommandHandler([this, formName] { addExternalFormCommand(formName); });
        view->setEditCommandHandler([this, formName](const QString& name) {
            editExternalFormCommand(formName, name, true);
        });
        view->setRemoveCommandHandler([this, formName](const QString& name, QString* error) {
            return removeExternalFormCommand(formName, name, true, error);
        });
        view->setSaveModuleHandler([this, formName](const QString& text, QString* error) {
            return saveExternalFormModule(formName, text, error);
        });
        view->setModuleModifiedHandler([this](bool) { updateDesignerActions(); });
    }
    view->setHistoryChangedHandler([this] { updateDesignerActions(); });
    view->setStyleNames(styleNames_);
    // Пиктограммы команд — растром из payload общих картинок базы (ADR-0136).
    view->setPictureResolver([this](const std::u16string& reference) {
        return formPicturePixmap(reference);
    });
    // Определяемый тип реквизита формы записан GUID-ом: имя типа («Денежная
    // сумма») отдаёт конфигурация, и поле-итог получает вид числа.
    view->setTypeNameResolver([this](const std::u16string& guid) {
        return cfReader_ != nullptr ? cfReader_->typeNameForGuid(guid) : std::u16string();
    });
    // Владелец формы известен — значит, её элементы правятся в бинарном
    // payload: у справочника и документа писатели одни и те же и находят
    // владельца по имени (ADR-0063, ADR-0166).
    const QString ownerName = !catalogName.isEmpty() ? catalogName : documentName;
    if (!ownerName.isEmpty() && !formName.isEmpty()) {
        view->setAddFieldHandler([this, ownerName, formName](const QString& group) {
            addFieldToFormInDatabase(ownerName, formName, group);
        });
        view->setAddGroupHandler([this, ownerName, formName](const QString&) {
            addGroupToFormInDatabase(ownerName, formName);
        });
        // Кнопка, удаление и порядок — те же писатели payload, что у CLI
        // (ADR-0177): диалог кнопки спрашивает команду и обработчик.
        view->setAddButtonHandler([this, ownerName, formName](const FormView::NewButton& button) {
            QString error;
            if (!writeButtonToFormInDatabase(ownerName, formName, button.name, button.title,
                                             button.command, button.action, button.container,
                                             &error)) {
                QMessageBox::warning(this, QStringLiteral("Новая кнопка"), error);
            }
        });
        // Надпись: контейнер выбирает дерево — группа или страница кладут её
        // внутрь себя, любой другой элемент оставляет на верхнем уровне
        // (ADR-0179).
        view->setAddDecorationHandler(
            [this, ownerName, formName](const FormView::NewDecoration& decoration) {
                QString error;
                if (!writeDecorationToFormInDatabase(ownerName, formName, decoration.name,
                                                     decoration.title, decoration.container,
                                                     &error)) {
                    QMessageBox::warning(this, QStringLiteral("Новая надпись"), error);
                }
            });
        // Страницы: группа страниц ложится в выбранную группу или страницу,
        // страница — в выбранную группу страниц (ADR-0180).
        view->setAddPagesHandler(
            [this, ownerName, formName](const FormView::NewPages& pages) {
                QString error;
                if (!writePagesToFormInDatabase(ownerName, formName, pages.name, pages.title,
                                                pages.container, &error)) {
                    QMessageBox::warning(this, QStringLiteral("Новые страницы"), error);
                }
            });
        view->setAddPageHandler([this, ownerName, formName](const FormView::NewPage& page) {
            QString error;
            if (!writePageToFormInDatabase(ownerName, formName, page.pages, page.name, page.title,
                                           &error)) {
                QMessageBox::warning(this, QStringLiteral("Новая страница"), error);
            }
        });
        view->setRemoveItemHandler(
            [this, ownerName, formName](const QString& item, QString* error) {
                return removeFormItemFromDatabase(ownerName, formName, item, error);
            });
        view->setMoveItemHandler(
            [this, ownerName, formName](const QString& item, int offset, QString* error) {
                return moveFormItemInDatabase(ownerName, formName, item, offset, error);
            });
        view->setSaveItemHandler([this, ownerName, formName](const v8::form::Item& item,
                                                            bool eventsChanged,
                                                            QString* error) {
            return updateFormItemInDatabase(ownerName, formName, item, eventsChanged, error);
        });
        // Заголовок формы и её события: обе правки лежат в заголовке двоичной
        // формы, пишутся одной стадией и одним применением (ADR-0197).
        view->setSaveFormSettingsHandler(
            [this, ownerName, formName](const v8::form::Form& form, bool headerChanged,
                                        bool eventsChanged, QString* error) {
                return updateFormSettingsInDatabase(ownerName, formName, form, headerChanged,
                                                    eventsChanged, error);
            });
        // История формы из базы — снимок её payload, а не всего файла
        // конфигурации: отмена возвращает только эту форму.  Остальные
        // открытые вкладки и изменения других форм не затрагиваются.
        const std::filesystem::path historyDatabase =
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
        if (!historyDatabase.empty()) {
            view->setHistoryHandlers(
                [this, ownerName, formName](QByteArray* bytes, QString* error) {
                    return readFormPayloadSnapshotInDatabase(ownerName, formName, bytes, error);
                },
                [this, ownerName, formName](const QByteArray& bytes, QString* error) {
                    return restoreFormPayloadInDatabase(ownerName, formName, bytes, error);
                });
        }
        // Перенос поля в группу, на корень и порядок внутри группы уже есть
        // у писателей формы из базы — подключаем их к тому же drag-and-drop,
        // что и у внешней формы.
        view->setMoveFieldToGroupHandler(
            [this, ownerName, formName](const QString& field, const QString& group,
                                        QString* error) {
                return writeFieldToGroupInDatabase(ownerName, formName, field, group, error);
            });
        view->setMoveFieldOutOfGroupHandler(
            [this, ownerName, formName](const QString& field, const QString& group,
                                        QString* error) {
                return writeFieldOutOfGroupInDatabase(ownerName, formName, field, group,
                                                       error);
            });
        view->setMoveFieldInGroupHandler(
            [this, ownerName, formName](const QString& field, const QString& group, bool up,
                                        QString* error) {
                return writeFieldOrderInDatabase(ownerName, formName, group, field, up,
                                                  error);
            });
    }
    view->setForm(form, title, elementName);
    view->setSelectionHandler([this] { updateDocumentPanels(); });
    addContentTab(elementName, title, view);
    if (QMdiSubWindow* sub = tabs_->subWindowFor(view)) {
        sub->showMaximized();
    }
    updateDocumentPanels();
}

void MainWindow::openTemplateTab(const QString& title, const QString& elementName,
                                 const std::vector<std::uint8_t>& payload,
                                 const BaseTemplateRef& ref) {
    if (QWidget* existing = contentTabs_.value(elementName)) {
        tabs_->setCurrentWidget(existing);
        statusBar()->showMessage(QStringLiteral("Открыт: ") + title);
        return;
    }
    // У файловой базы тело лежит в CONFIG/CONFIGSAVE; у внешнего объекта
    // макет лежит отдельным элементом контейнера и пишется в .epf/.erf.
    // `.cf`/`.cfe` по-прежнему только читаются (ADR-0008 п.2).
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    const bool editable = ref.valid() && (ref.external || !database.empty());
    const bool isMxl = v8::mxl::looksLikeMxl(payload);

    // У внешнего объекта пустое тело не говорит о виде макета: текстовый
    // документ без тела — не табличный. В редактор MXL открываем только
    // распознанный MXL; созданный из конфигуратора табличный документ имеет
    // непустой платформенный заголовок.
    if (editable && (isMxl || (!ref.external && payload.empty()))) {
        auto* editor = new v8::mxledit::MxlEditor(tabs_);
        if (!payload.empty()) {
            QString error;
            if (!editor->loadBytes(payload, elementName, &error)) {
                editor->deleteLater();
                showContentMessage(elementName, title + QStringLiteral(" — ошибка"),
                                   QStringLiteral("Не удалось разобрать табличный документ MXL.\n\n"
                                                  "Элемент: %1\nРазмер данных: %2 байт.\n\n%3")
                                       .arg(elementName)
                                       .arg(static_cast<qulonglong>(payload.size()))
                                       .arg(error));
                return;
            }
            // Пустой макет платформы — ноль строк: вводить в него некуда,
            // поэтому показывается сетка, как «Вставить макет» в 1С.
            if (!editor->hasDocument() || editor->session()->document().rowCount() == 0) {
                editor->newDocument(20, 10);
            }
        } else {
            editor->newDocument(20, 10);
        }
        editor->setTitle(title);
        baseTemplates_.insert(editor, ref);
        editor->setSaveHandler([this, editor](QString* error) {
            (void)error;
            return saveBaseTemplate(editor);
        });
        addMxlEditorTab(editor, elementName);
        statusBar()->showMessage(
            QStringLiteral("Открыт на правку макет: %1").arg(title));
        return;
    }

    // У внешнего макета пустое тело — нормальное состояние (например,
    // созданного без тела): показываем страницу, откуда тело можно задать,
    // а не тупиковое сообщение.
    if (payload.empty() && !ref.external) {
        showContentMessage(
            elementName, title + QStringLiteral(" — пусто"),
            QStringLiteral("Элемент %1 пуст: данных макета в файле нет.").arg(elementName));
        return;
    }

    if (isMxl) {
        v8::mxl::Document document;
        std::u16string error;
        if (!v8::mxl::parseBytes(payload, &document, &error)) {
            showContentMessage(elementName, title + QStringLiteral(" — ошибка"),
                               QStringLiteral("Не удалось разобрать табличный документ MXL.\n\n"
                                              "Элемент: %1\nРазмер данных: %2 байт.\n\n%3")
                                   .arg(elementName)
                                   .arg(static_cast<qulonglong>(payload.size()))
                                   .arg(toQString(error)));
            return;
        }
        auto* view = new MxlView(tabs_);
        view->setDocument(document, elementName);
        addContentTab(elementName, title, view);
        return;
    }

    // Остальные макеты 1С держит в двоичном виде: конфигуратор открывает их
    // редактором двоичных данных.  Показываем размер и начало данных.
    std::vector<std::uint8_t> previewBytes = payload;
    std::optional<v8::metadata::cf::ExternalTemplateKind> externalKind;
    if (ref.external) {
        v8::metadata::cf::ExternalTemplateKind kind =
            v8::metadata::cf::ExternalTemplateKind::SpreadsheetDocument;
        std::u16string readError;
        if (!v8::metadata::cf::readExternalTemplateBody(
                std::filesystem::path(cfPath_.toStdU16String()), ref.name, &kind, &previewBytes,
                &readError)) {
            appendOutput(toQString(readError));
            showContentMessage(elementName, title + QStringLiteral(" — ошибка"),
                               QStringLiteral("Не удалось прочитать тело макета %1:\n%2")
                                   .arg(elementName, toQString(readError)));
            return;
        }
        externalKind = kind;
    }

    auto* page = new QWidget(tabs_);
    auto* layout = new QVBoxLayout(page);
    const QString bodySize = QString::number(static_cast<qulonglong>(previewBytes.size()));
    const QString externalKindName =
        externalKind.has_value()
            ? toQString(std::u16string(v8::metadata::cf::externalTemplateKindName(*externalKind)))
            : QString();
    const QString hintText =
        ref.external
            ? (previewBytes.empty()
                   ? QStringLiteral("Макет %1: тело не задано (0 байт). Замените его из файла.")
                         .arg(externalKindName)
                   : QStringLiteral("Макет %1: тело %2 байт. Замените его из файла или очистите.")
                         .arg(externalKindName, bodySize))
            : QStringLiteral("Двоичные данные макета: %1 байт. "
                             "Табличный документ MXL не найден.")
                  .arg(bodySize);
    auto* hint = v8::shell::label(hintText, v8::shell::LabelRole::Hint, page);
    hint->setWordWrap(true);
    hint->setObjectName(QStringLiteral("contentHint"));
    hint->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* edit = new QPlainTextEdit(page);
    edit->setReadOnly(true);
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPointSize(10);
    edit->setFont(font);
    edit->setLineWrapMode(QPlainTextEdit::NoWrap);
    if (externalKind == v8::metadata::cf::ExternalTemplateKind::TextDocument) {
        std::u16string text;
        std::u16string readError;
        if (cfReader_ != nullptr && cfReader_->readPayloadText(previewBytes, &text, &readError)) {
            edit->setPlainText(toQString(text));
            edit->setLineWrapMode(QPlainTextEdit::WidgetWidth);
        } else {
            edit->setPlainText(hexPreview(previewBytes, 4096));
        }
    } else {
        edit->setPlainText(hexPreview(previewBytes, 4096));
    }
    layout->addWidget(hint);
    layout->addWidget(edit, 1);
    if (ref.external) {
        auto* actions = new QHBoxLayout();
        auto* replace = new QPushButton(QStringLiteral("Заменить тело из файла…"), page);
        replace->setObjectName(QStringLiteral("externalTemplateReplaceBodyButton"));
        auto* save = new QPushButton(QStringLiteral("Сохранить тело в файл…"), page);
        save->setObjectName(QStringLiteral("externalTemplateSaveBodyButton"));
        auto* clear = new QPushButton(QStringLiteral("Очистить тело"), page);
        clear->setObjectName(QStringLiteral("externalTemplateClearBodyButton"));
        clear->setEnabled(!previewBytes.empty());
        actions->addWidget(replace);
        actions->addWidget(save);
        actions->addWidget(clear);
        actions->addStretch(1);
        layout->addLayout(actions);

        const QString templateKey = elementName;
        const BaseTemplateRef templateRef = ref;
        const std::vector<std::uint8_t> previewData = previewBytes;
        connect(replace, &QPushButton::clicked, this, [this, templateKey, templateRef] {
            const QString bodyPath = QFileDialog::getOpenFileName(
                this, QStringLiteral("Заменить тело макета"), QFileInfo(cfPath_).absolutePath(),
                QStringLiteral("Все файлы (*)"));
            if (bodyPath.isEmpty()) {
                return;
            }
            QFile bodyFile(bodyPath);
            if (!bodyFile.open(QIODevice::ReadOnly)) {
                QMessageBox::warning(
                    this, QStringLiteral("Тело макета"),
                    QStringLiteral("Не удалось открыть файл тела макета:\n%1").arg(bodyPath));
                return;
            }
            const QByteArray bytes = bodyFile.readAll();
            const std::vector<std::uint8_t> body(bytes.begin(), bytes.end());
            replaceExternalTemplateBody(templateKey, templateRef, body);
        });
        connect(save, &QPushButton::clicked, this, [this, previewData] {
            const QString suggested =
                QFileInfo(cfPath_).absoluteDir().filePath(QStringLiteral("template-body.bin"));
            const QString savePath =
                QFileDialog::getSaveFileName(this, QStringLiteral("Сохранить тело макета"),
                                             suggested, QStringLiteral("Все файлы (*)"));
            if (savePath.isEmpty()) {
                return;
            }
            QFile bodyFile(savePath);
            if (!bodyFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                QMessageBox::warning(
                    this, QStringLiteral("Тело макета"),
                    QStringLiteral("Не удалось создать файл тела макета:\n%1").arg(savePath));
                return;
            }
            bool ok = true;
            if (!previewData.empty()) {
                const qint64 written =
                    bodyFile.write(reinterpret_cast<const char*>(previewData.data()),
                                   static_cast<qint64>(previewData.size()));
                ok = written == static_cast<qint64>(previewData.size());
            }
            bodyFile.close();
            if (!ok) {
                QMessageBox::warning(
                    this, QStringLiteral("Тело макета"),
                    QStringLiteral("Не удалось записать файл тела макета:\n%1").arg(savePath));
                return;
            }
            appendOutput(QStringLiteral("Тело макета сохранено в файл: %1 (%2 байт).")
                             .arg(savePath)
                             .arg(static_cast<qulonglong>(previewData.size())));
        });
        connect(clear, &QPushButton::clicked, this, [this, templateKey, templateRef] {
            if (QMessageBox::question(
                    this, QStringLiteral("Очистить тело макета"),
                    QStringLiteral("Удалить тело макета из файла? Описание макета и его тип "
                                   "сохранятся.")) != QMessageBox::Yes) {
                return;
            }
            replaceExternalTemplateBody(templateKey, templateRef, std::vector<std::uint8_t>{});
        });
    }
    addContentTab(elementName, title, page);
}

bool MainWindow::replaceExternalTemplateBody(const QString& elementName, const BaseTemplateRef& ref,
                                             const std::vector<std::uint8_t>& body) {
    if (cfReader_ == nullptr || !ref.external || ref.name.empty()) {
        return false;
    }
    // Вкладка могла быть открыта до переименования макета (A3).  Имя ищем в
    // описателе по тем же GUID-ам, а не берём из захваченного BaseTemplateRef.
    std::u16string currentName = ref.name;
    std::u16string payloadGuid = elementName.toStdU16String();
    if (payloadGuid.size() > 2 && payloadGuid.ends_with(u".0")) {
        payloadGuid.resize(payloadGuid.size() - 2);
        std::u16string nameFromDescriptor;
        if (cfReader_->readReferenceName(payloadGuid, &nameFromDescriptor, nullptr, nullptr) &&
            !nameFromDescriptor.empty() && nameFromDescriptor != payloadGuid) {
            currentName = nameFromDescriptor;
        }
    }

    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    v8::metadata::cf::ExternalTemplateUpdate update;
    update.name = currentName;
    update.body = body;
    std::u16string failure;
    const bool written = v8::metadata::cf::updateExternalTemplate(path, update, nullptr, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        QMessageBox::warning(this, QStringLiteral("Макет не записан"), toQString(failure));
        return false;
    }

    if (QWidget* old = contentTabs_.take(elementName)) {
        const int index = tabs_->indexOf(old);
        if (index >= 0) {
            tabs_->removeTab(index);
        }
        old->deleteLater();
    }
    BaseTemplateRef currentRef = ref;
    currentRef.name = currentName;
    appendOutput(body.empty()
                     ? QStringLiteral("Тело макета «%1» очищено.").arg(toQString(currentName))
                     : QStringLiteral("Тело макета «%1» заменено: %2 байт.")
                           .arg(toQString(currentName))
                           .arg(static_cast<qulonglong>(body.size())));
    openTemplateTab(toQString(currentName), elementName, body, currentRef);
    return true;
}

bool MainWindow::saveBaseTemplate(v8::mxledit::MxlEditor* editor, bool interactive) {
    if (editor == nullptr) {
        return false;
    }
    const BaseTemplateRef ref = baseTemplates_.value(editor);
    if (!ref.valid()) {
        return false;
    }
    QString message;
    std::vector<std::uint8_t> bytes;
    if (!editor->toBytes(&bytes, &message) || !editor->session()) {
        appendOutput(message);
        return false;
    }
    const v8::mxl::Document& document = editor->session()->document();

    // §5.10: перед записью в базу — проверка целостности и обязательный
    // round-trip «разобрать → собрать → разобрать».
    const std::vector<v8::mxl::Issue> issues = v8::mxl::validate(document);
    if (v8::mxl::hasErrors(issues)) {
        QString details;
        for (const v8::mxl::Issue& issue : issues) {
            if (issue.isError()) {
                details += QStringLiteral("• ") + toQString(issue.text) + QLatin1Char('\n');
            }
        }
        QMessageBox::warning(
            this, QStringLiteral("Макет не записан"),
            QStringLiteral("Документ не прошёл проверку целостности, поэтому не записан:\n\n%1")
                .arg(details));
        return false;
    }
    std::u16string failure;
    v8::mxl::Document reopened;
    if (!v8::mxl::parseBytes(bytes, &reopened, &failure) ||
        v8::mxl::hasErrors(v8::mxl::validate(reopened)) ||
        !sameTemplateContent(document, reopened)) {
        appendOutput(toQString(failure));
        QMessageBox::warning(this, QStringLiteral("Макет не записан"),
                             QStringLiteral("Написанный макет не читается обратно так же, как "
                                            "открыт: запись отменена."));
        return false;
    }

    if (interactive) {
        const QString ownerText =
            ref.common ? QStringLiteral("Общий макет")
                       : QStringLiteral("%1.%2").arg(toQString(ref.kind), toQString(ref.ownerName));
        const QString target = ref.external
                                   ? QStringLiteral("файл %1").arg(QFileInfo(cfPath_).fileName())
                                   : QStringLiteral("базу %1").arg(QFileInfo(cfPath_).fileName());
        QString confirmation =
            QStringLiteral("Макет «%1» будет записан в %2.\n\n"
                           "Владелец: %3\n"
                           "Размер: %4 × %5\n"
                           "Областей: %6, объединений: %7")
                .arg(toQString(ref.name), target, ownerText)
                .arg(document.rowCount())
                .arg(document.maxColumn() + 1)
                .arg(static_cast<qulonglong>(document.namedAreas.size()))
                .arg(static_cast<qulonglong>(document.merges.size()));
        if (!ref.external) {
            confirmation += QStringLiteral("\n\nПеред записью создаётся резервная копия файла базы.");
        }
        QMessageBox box(QMessageBox::Question,
                        ref.external ? QStringLiteral("Записать макет в файл")
                                     : QStringLiteral("Записать макет в базу"),
                        confirmation, QMessageBox::NoButton, this);
        QAbstractButton* write =
            box.addButton(ref.external ? QStringLiteral("Записать в файл")
                                       : QStringLiteral("Записать в базу"),
                          QMessageBox::AcceptRole);
        box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(qobject_cast<QPushButton*>(write));
        box.exec();
        if (box.clickedButton() != write) {
            return false;
        }
    }

    if (ref.external) {
        // Reader держит файл открытым, а updateExternalTemplate заменяет его
        // целиком: освобождаем чтение до записи и перечитываем после неё.
        cfReader_.reset();
        QGuiApplication::setOverrideCursor(Qt::WaitCursor);
        v8::metadata::cf::ExternalTemplateUpdate update;
        update.name = ref.name;
        update.body = bytes;
        const bool written = v8::metadata::cf::updateExternalTemplate(
            std::filesystem::path(cfPath_.toStdU16String()), update, nullptr, &failure);
        QGuiApplication::restoreOverrideCursor();
        reloadConfigurationSilently();
        if (!written) {
            appendOutput(toQString(failure));
            QMessageBox::warning(this, QStringLiteral("Макет не записан"), toQString(failure));
            return false;
        }
        editor->markSavedBytes(std::move(bytes));
        appendOutput(QStringLiteral("Макет «%1» записан в файл %2 (областей: %3).")
                         .arg(toQString(ref.name), QFileInfo(cfPath_).fileName())
                         .arg(static_cast<qulonglong>(document.namedAreas.size())));
        statusBar()->showMessage(
            QStringLiteral("Макет «%1» записан в файл").arg(toQString(ref.name)), 6000);
        return true;
    }

    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        appendOutput(QStringLiteral("Макет не записан: база не является файловой."));
        return false;
    }
    // Reader держит файл открытым на чтение, а правка заменяет его целиком.
    cfReader_.reset();
    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    v8::storage::WriteOptions options;
    std::unique_ptr<v8::storage::DatabaseEditor> dbEditor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    bool written = false;
    if (dbEditor != nullptr) {
        v8::metadata::ObjectResult result;
        written = ref.common
                      ? v8::metadata::writeObjectPayloadBytes(*dbEditor, u"CommonTemplate",
                                                              ref.name, u"0", bytes, &result,
                                                              &failure)
                      : v8::metadata::writeObjectTemplatePayload(
                            *dbEditor, ref.kind, ref.ownerName, ref.name, bytes, &result,
                            &failure);
        written = written && dbEditor->save(&failure);
        if (!written) {
            dbEditor->discard();
        }
    }
    dbEditor.reset();
    QGuiApplication::restoreOverrideCursor();
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        QMessageBox::warning(this, QStringLiteral("Макет не записан"), toQString(failure));
        return false;
    }
    v8::metadata::invalidatePlatformCache(database, &failure);
    editor->markSavedBytes(std::move(bytes));
    appendOutput(QStringLiteral("Макет «%1» записан в базу %2 (областей: %3).")
                     .arg(toQString(ref.name), QFileInfo(cfPath_).fileName())
                     .arg(static_cast<qulonglong>(document.namedAreas.size())));
    statusBar()->showMessage(
        QStringLiteral("Макет «%1» записан в базу").arg(toQString(ref.name)), 6000);
    return true;
}

v8::mxledit::MxlEditor* MainWindow::currentMxlEditor() const {
    if (tabs_ == nullptr || tabs_->currentWidget() == nullptr) {
        return nullptr;
    }
    return mxlEditors_.value(tabs_->currentWidget(), nullptr);
}

bool MainWindow::openMxlFile(const QString& path) {
    const QString key = QStringLiteral("mxl:") + QFileInfo(path).absoluteFilePath();
    if (QWidget* existing = contentTabs_.value(key)) {
        tabs_->setCurrentWidget(existing);
        statusBar()->showMessage(QStringLiteral("Открыт макет: ") + path);
        return true;
    }
    auto* editor = new v8::mxledit::MxlEditor(tabs_);
    QString error;
    if (!editor->loadFile(path, &error)) {
        editor->deleteLater();
        // Диалог здесь не годится: `--open-mxl` идёт без человека у экрана,
        // модальное окно остановило бы прогон.
        appendOutput(QStringLiteral("Макет не открыт: %1\n%2").arg(path, error));
        statusBar()->showMessage(QStringLiteral("Макет не открыт: ") + error, 6000);
        return false;
    }
    addMxlEditorTab(editor, key);
    statusBar()->showMessage(QStringLiteral("Открыт макет: ") + path);
    return true;
}

void MainWindow::newMxlDocument() {
    auto* editor = new v8::mxledit::MxlEditor(tabs_);
    editor->newDocument(20, 10);
    addMxlEditorTab(editor, QStringLiteral("mxl:new:%1").arg(++mxlNewCounter_));
    statusBar()->showMessage(QStringLiteral("Новый макет"));
}

void MainWindow::addMxlEditorTab(v8::mxledit::MxlEditor* editor, const QString& key) {
    if (editor == nullptr) {
        return;
    }
    const int index = tabs_->addTab(editor, editor->displayTitle());
    contentTabs_.insert(key, editor);
    mxlEditors_.insert(editor, editor);
    tabs_->setTabToolTip(index, editor->filePath().isEmpty() ? QStringLiteral("Новый макет")
                                                           : editor->filePath());
    if (QMdiSubWindow* sub = tabs_->subWindowFor(editor)) {
        sub->showMaximized();
    }
    const auto updateTab = [this, editor] {
        const int position = tabs_->indexOf(editor);
        if (position >= 0) {
            tabs_->setTabText(position, editor->displayTitle());
        }
    };
    connect(editor, &v8::mxledit::MxlEditor::titleChanged, this, updateTab);
    connect(editor, &v8::mxledit::MxlEditor::dirtyChanged, this, [this, updateTab](bool) {
        updateTab();
        updateDesignerActions();
    });
    connect(editor, &v8::mxledit::MxlEditor::statusMessage, this, [this](const QString& text) {
        statusBar()->showMessage(text, 6000);
    });
    connect(editor, &v8::mxledit::MxlEditor::canUndoChanged, this,
            [this](bool) { updateDesignerActions(); });
    connect(editor, &v8::mxledit::MxlEditor::canRedoChanged, this,
            [this](bool) { updateDesignerActions(); });
    tabs_->setCurrentWidget(editor);
    editor->focusCanvas();
    updateDesignerActions();
    updateDocumentPanels();
}

bool MainWindow::saveMxlEditor(v8::mxledit::MxlEditor* editor) {
    if (editor == nullptr) {
        return false;
    }
    QString error;
    // Макет из базы: обработчик вкладки пишет его в тело базы, файл не нужен.
    if (baseTemplates_.contains(editor)) {
        if (!editor->save(&error)) {
            if (!error.isEmpty()) {
                appendOutput(error);
            }
            return false;
        }
        return true;
    }
    if (editor->filePath().isEmpty()) {
        QString suggested = editor->displayTitle();
        suggested.remove(QLatin1Char('*'));
        suggested = suggested.trimmed();
        if (!suggested.endsWith(QStringLiteral(".mxl"), Qt::CaseInsensitive)) {
            suggested += QStringLiteral(".mxl");
        }
        const QString path = QFileDialog::getSaveFileName(
            this, QStringLiteral("Сохранить макет"), suggested,
            QStringLiteral("Макеты 1С (*.mxl);;Все файлы (*)"));
        if (path.isEmpty()) {
            return false;
        }
        if (!editor->saveAs(path, &error)) {
            appendOutput(error);
            return false;
        }
        const int index = tabs_->indexOf(editor);
        if (index >= 0) {
            tabs_->setTabToolTip(index, path);
        }
        return true;
    }
    if (!editor->save(&error)) {
        appendOutput(error);
        return false;
    }
    return true;
}

bool MainWindow::saveCurrentMxl() {
    return saveMxlEditor(currentMxlEditor());
}

bool MainWindow::saveCurrentMxlAs() {
    v8::mxledit::MxlEditor* editor = currentMxlEditor();
    if (editor == nullptr) {
        return false;
    }
    QString suggested = editor->filePath();
    if (suggested.isEmpty()) {
        suggested = editor->displayTitle();
        suggested.remove(QLatin1Char('*'));
        suggested = suggested.trimmed();
        if (suggested.isEmpty()) {
            suggested = QStringLiteral("Макет");
        }
    }
    if (!suggested.endsWith(QStringLiteral(".mxl"), Qt::CaseInsensitive)) {
        suggested += QStringLiteral(".mxl");
    }
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Сохранить макет как"), suggested,
        QStringLiteral("Макеты 1С (*.mxl);;Все файлы (*)"));
    if (path.isEmpty()) {
        return false;
    }
    QString error;
    if (!editor->saveAs(path, &error)) {
        appendOutput(error);
        return false;
    }
    const int index = tabs_->indexOf(editor);
    if (index >= 0) {
        tabs_->setTabToolTip(index, path);
    }
    appendOutput(QStringLiteral("Макет сохранён в файл: %1").arg(path));
    return true;
}

bool MainWindow::saveCurrentTemplateToBase() {
    v8::mxledit::MxlEditor* editor = currentMxlEditor();
    if (editor == nullptr || !baseTemplates_.contains(editor)) {
        appendOutput(QStringLiteral("Макет из базы не открыт: сохранять в базу нечего."));
        return false;
    }
    return saveBaseTemplate(editor, false);
}

bool MainWindow::maybeCloseMxlEditor(v8::mxledit::MxlEditor* editor) {
    if (editor == nullptr || !editor->isDirty()) {
        return true;
    }
    QMessageBox box(
        QMessageBox::Question, QStringLiteral("Несохранённый макет"),
        QStringLiteral("Макет «%1» изменён. Сохранить изменения?").arg(editor->displayTitle()),
        QMessageBox::NoButton, this);
    QAbstractButton* save = box.addButton(QStringLiteral("Сохранить"), QMessageBox::AcceptRole);
    QAbstractButton* discard =
        box.addButton(QStringLiteral("Не сохранять"), QMessageBox::DestructiveRole);
    QAbstractButton* cancel = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(qobject_cast<QPushButton*>(save));
    box.exec();
    if (box.clickedButton() == cancel || box.clickedButton() == nullptr) {
        return false;
    }
    if (box.clickedButton() == discard) {
        return true;
    }
    return saveMxlEditor(editor);
}

void MainWindow::openExchangePlanCommandModule(int categoryIndex, int objectIndex,
                                               int entryIndex) {
    if (cfReader_ == nullptr) {
        return;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    const v8::metadata::cf::Section* commands =
        object.section(v8::metadata::cf::SectionKind::Commands);
    if (commands == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(commands->entries.size())) {
        return;
    }
    const v8::metadata::cf::Entry& entry = commands->entries[entryIndex];
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return;
    }
    const std::u16string elementName = entry.guid + u".2";
    std::u16string text;
    bool present = false;
    std::u16string error;
    if (!v8::metadata::readExchangePlanCommandModule(database, object.name, entry.name, &text,
                                                    &present, &error)) {
        appendOutput(toQString(error));
        return;
    }
    CatalogModuleBinding binding;
    binding.commandModule = true;
    binding.planName = object.name;
    binding.commandName = entry.name;
    const QString title = toQString(object.displayName()) + QStringLiteral(": команда «") +
                          toQString(entry.name) + QStringLiteral("» — модуль команды");
    openModuleTab(title, toQString(elementName), toQString(text), present, &binding);
}

void MainWindow::openObjectModule(int categoryIndex, int objectIndex, int moduleIndex) {
    if (cfReader_ == nullptr) {
        return;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];

    const std::vector<v8::metadata::cf::ObjectModule> modules = cfReader_->objectModules(object);
    if (moduleIndex < 0 || moduleIndex >= static_cast<int>(modules.size())) {
        return;
    }
    const v8::metadata::cf::ObjectModule& module = modules[moduleIndex];
    // В заголовке вкладки — объект и модуль, как в заголовке окна 1С: иначе
    // два модуля менеджера разных справочников выглядели бы одинаково.
    const QString title =
        toQString(object.displayName()) + QStringLiteral(": ") + toQString(module.title);

    // Правка модулей пока есть только у справочников (ADR-0040): у остальных
    // видов объектов нет ни измеренного формата записи, ни проверки.
    CatalogModuleBinding binding;
    bool editable = false;
    const v8::metadata::cf::ConfigurationKind configurationKind =
        cfReader_->configuration().kind;
    if (configurationKind == v8::metadata::cf::ConfigurationKind::ExternalProcessing ||
        configurationKind == v8::metadata::cf::ConfigurationKind::ExternalReport) {
        // У внешней обработки/отчёта один модуль объекта; он лежит в том же
        // контейнере .epf/.erf и правится без 1CD (ADR-0235).
        binding.externalModule = true;
        binding.objectName = object.name;
        editable = true;
    }
    const CfCatalog::CategoryInfo* categoryInfo = CfCatalog::category(toQString(category.guid));
    if (!binding.externalModule && categoryInfo != nullptr &&
        categoryInfo->typeTitle == QStringLiteral("Справочник")) {
        if (module.title == u"Модуль объекта") {
            binding.kind = v8::metadata::CatalogModuleKind::Object;
            editable = true;
        } else if (module.title == u"Модуль менеджера") {
            binding.kind = v8::metadata::CatalogModuleKind::Manager;
            editable = true;
        }
        binding.objectName = object.name;
    } else if (!binding.externalModule && object.typeTitle == u"Общий модуль") {
        // У общего модуля единственный модуль; пишется updateCommonModule.
        binding.commonModule = true;
        binding.objectName = object.name;
        editable = true;
    }
    openModuleTab(title, toQString(module.elementName), toQString(module.text), module.present,
                  editable ? &binding : nullptr);
}

void MainWindow::openModuleTab(const QString& title, const QString& elementName,
                               const QString& text, bool present,
                               const CatalogModuleBinding* binding, const QString& tabKey) {
    // У корневого модуля в базе без конфигурации имени ещё нет: ключом вкладки
    // служит заголовок, иначе две вкладки «Создать: …» заняли бы один ключ.
    const QString key = tabKey.isEmpty() ? elementName : tabKey;
    if (QWidget* existing = moduleTabs_.value(key)) {
        lastModuleTab_ = existing;
        tabs_->setCurrentWidget(existing);
        statusBar()->showMessage(QStringLiteral("Открыт: ") + title);
        return;
    }

    auto* tab = new QWidget(tabs_);
    auto* layout = new QVBoxLayout(tab);
    const QString hintText =
        present ? QStringLiteral("Только чтение: текст модуля из базы, элемент %1").arg(elementName)
                : elementName.isEmpty()
                      ? QStringLiteral("Модуль не заполнен")
                      : QStringLiteral("Модуль не заполнен: элемента %1 в файле нет")
                            .arg(elementName);
    QString hint;
    if (binding != nullptr) {
        if (binding->externalModule) {
            hint = QStringLiteral("Правка: Ctrl+S сохраняет модуль в файл (элемент %1)")
                       .arg(elementName);
        } else {
            hint = elementName.isEmpty()
                       ? QStringLiteral("Правка: Ctrl+S создаст конфигурацию и запишет модуль")
                       : QStringLiteral("Правка: Ctrl+S сохраняет модуль в базу (элемент %1)")
                             .arg(elementName);
        }
    } else {
        hint = hintText;
    }
    auto* hintLabel = v8::shell::label(hint, v8::shell::LabelRole::Hint, tab);
    hintLabel->setObjectName(QStringLiteral("contentHint"));
    hintLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* editor = new BslEditor(tab);
    QFont editorFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    editorFont.setPointSize(11);
    editor->setFont(editorFont);
    editor->setTabStopDistance(QFontMetricsF(editorFont).horizontalAdvance(QLatin1Char(' ')) * 4);
    editor->setLineWrapMode(QPlainTextEdit::NoWrap);
    // Модуль справочника правится и сохраняется в CONFIG (ADR-0040); остальное
    // остаётся только для чтения: записывать его пока некуда.
    editor->setReadOnly(binding == nullptr);
    editor->setPlainText(text);

    layout->addWidget(hintLabel);
    layout->addWidget(editor);

    const int tabIndex = tabs_->addTab(tab, title);
    tabs_->setTabToolTip(
        tabIndex,
        QStringLiteral("%1\nЭлемент: %2")
            .arg(title, elementName.isEmpty() ? QStringLiteral("появится при сохранении")
                                              : elementName));
    moduleTabs_.insert(key, tab);
    moduleTabEditors_.insert(tab, editor);
    if (binding != nullptr) {
        moduleBindings_.insert(tab, *binding);
        moduleDirty_.insert(tab, false);
        // Звёздочка в заголовке — тот же признак несохранённых правок, что и
        // в редакторах 1С; сохраняется только по Ctrl+S или пункту меню.
        connect(editor->document(), &QTextDocument::modificationChanged, this,
                [this, tab, title, editor](bool modified) {
                    const int index = tabs_->indexOf(tab);
                    if (index < 0) {
                        return;
                    }
                    moduleDirty_[tab] = modified;
                    tabs_->setTabText(index, modified ? title + QStringLiteral(" *") : title);
                    if (tabs_->currentWidget() == tab) {
                        updateDesignerActions();
                    }
                });
        editor->document()->setModified(false);
    }
    tabs_->setCurrentWidget(tab);
    statusBar()->showMessage(QStringLiteral("Открыт: ") + title);
}


bool MainWindow::openModuleByName(const QString& object, const QString& kindName) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    const std::u16string wanted = object.toStdU16String();
    for (std::size_t categoryIndex = 0; categoryIndex < configuration.categories.size();
         ++categoryIndex) {
        v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
        if (CfCatalog::category(toQString(category.guid)) == nullptr) {
            continue;
        }
        for (std::size_t objectIndex = 0; objectIndex < category.objects.size(); ++objectIndex) {
            v8::metadata::cf::Object& candidate = category.objects[objectIndex];
            if (!v8::base::equalsIgnoreCase(candidate.name, wanted)) {
                continue;
            }
            const std::vector<v8::metadata::cf::ObjectModule> modules =
                cfReader_->objectModules(candidate);
            const std::u16string wantedTitle =
                kindName == QStringLiteral("manager") ? u"Модуль менеджера" : u"Модуль объекта";
            for (std::size_t moduleIndex = 0; moduleIndex < modules.size(); ++moduleIndex) {
                if (modules[moduleIndex].title != wantedTitle) {
                    continue;
                }
                openObjectModule(static_cast<int>(categoryIndex), static_cast<int>(objectIndex),
                                 static_cast<int>(moduleIndex));
                return true;
            }
        }
    }
    return false;
}

bool MainWindow::saveModuleFile(const QString& object, const QString& kindName,
                              const QString& filePath) {
    CatalogModuleBinding binding;
    binding.objectName = object.toStdU16String();
    binding.commonModule = kindName == QStringLiteral("common");
    binding.kind = kindName == QStringLiteral("manager")
                       ? v8::metadata::CatalogModuleKind::Manager
                       : v8::metadata::CatalogModuleKind::Object;
    if (cfReader_ != nullptr &&
        (cfReader_->configuration().kind ==
             v8::metadata::cf::ConfigurationKind::ExternalProcessing ||
         cfReader_->configuration().kind ==
             v8::metadata::cf::ConfigurationKind::ExternalReport)) {
        binding.externalModule = true;
    }
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        statusBar()->showMessage(QStringLiteral("Не удалось открыть файл: ") + filePath);
        return false;
    }
    const QString text = QString::fromUtf8(file.readAll());
    QString error;
    if (!writeCatalogModule(binding, text, &error)) {
        // Smoke-прогон идёт без диалога: причина должна попасть в файл рядом
        // с базой, иначе неудачу нечем объяснить.
        qWarning("v8designer: модуль не сохранён: %s", qUtf8Printable(error));
        appendOutput(error);
        statusBar()->showMessage(error);
        return false;
    }
    return true;
}

bool MainWindow::writeCatalogModule(const CatalogModuleBinding& binding, const QString& text,
                                   QString* error) {
    // Reader держит файл открытым на чтение, а запись заменяет его целиком —
    // как и у правки справочника, файл освобождается до записи (ADR-0024).
    cfReader_.reset();
    if (binding.externalModule) {
        std::u16string failure;
        const std::filesystem::path path(cfPath_.toStdU16String());
        if (!v8::metadata::cf::writeExternalModule(path, text.toStdU16String(), &failure)) {
            reloadConfigurationSilently();
            if (error != nullptr) {
                *error = toQString(failure);
            }
            return false;
        }
        reloadConfigurationSilently();
        statusBar()->showMessage(QStringLiteral("Модуль сохранён в файл: %1").arg(cfPath_));
        return true;
    }
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), options,
            &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    v8::metadata::ModuleUpdateResult result;
    bool written = false;
    if (binding.rootModule) {
        v8::metadata::RootModuleWriteResult rootResult;
        written = v8::metadata::updateRootModule(*database, binding.rootKind,
                                                 text.toStdU16String(), &rootResult, &failure);
        if (written) {
            result.elementName = rootResult.elementName;
            result.text = rootResult.text;
            result.created = rootResult.created;
        }
    } else if (binding.commandModule) {
        written = v8::metadata::updateExchangePlanCommandModule(
            *database, binding.planName, binding.commandName, text.toStdU16String(), &result,
            &failure);
    } else if (binding.commonModule) {
        written = v8::metadata::updateCommonModule(*database, binding.objectName,
                                                   text.toStdU16String(), &result, &failure);
    } else {
        written = v8::metadata::updateCatalogModule(*database, binding.objectName, binding.kind,
                                                    text.toStdU16String(), &result, &failure);
    }
    if (!written) {
        database->discard();
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    if (!database->save(&failure)) {
        reloadConfigurationSilently();
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    // Дерево перечитывается из файла, вкладки модулей остаются: имена
    // элементов не менялись, а их текст теперь совпадает с базой.
    reloadConfigurationSilently();
    const QString verb = result.created ? QStringLiteral("создан") : QStringLiteral("сохранён");
    statusBar()->showMessage(
        QStringLiteral("Модуль %1: элемент %2").arg(verb, toQString(result.elementName)));
    return true;
}

bool MainWindow::reloadConfigurationSilently() {
    if (cfPath_.isEmpty()) {
        return false;
    }
    std::u16string error;
    std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(std::filesystem::path(cfPath_.toStdU16String()), &error);
    if (reader == nullptr) {
        appendOutput(toQString(error));
        return false;
    }
    cfReader_ = std::move(reader);
    rootModules_.clear();
    rootModulesLoaded_ = false;
    populateCfTree();
    refreshUpdateAvailability();
    // После записи дерево и число объектов изменились: строка состояния
    // должна показывать прочитанное состояние, а не открытое ранее.
    updateOpenStatus();
    return true;
}

bool MainWindow::setRootModuleFile(const QString& kindName, const QString& filePath) {
    v8::metadata::cf::RootModuleKind kind;
    if (kindName == QStringLiteral("managed")) {
        kind = v8::metadata::cf::RootModuleKind::ManagedApplication;
    } else if (kindName == QStringLiteral("session")) {
        kind = v8::metadata::cf::RootModuleKind::Session;
    } else if (kindName == QStringLiteral("external")) {
        kind = v8::metadata::cf::RootModuleKind::ExternalConnection;
    } else if (kindName == QStringLiteral("ordinary")) {
        kind = v8::metadata::cf::RootModuleKind::OrdinaryApplication;
    } else {
        appendOutput(QStringLiteral("Неизвестный корневой модуль: %1").arg(kindName));
        return false;
    }
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        appendOutput(QStringLiteral("Не удалось открыть модуль: %1").arg(filePath));
        return false;
    }
    QByteArray body = file.readAll();
    if (body.startsWith("\xEF\xBB\xBF")) {
        body.remove(0, 3);
    }
    CatalogModuleBinding binding;
    binding.rootModule = true;
    binding.rootKind = kind;
    QString error;
    if (!writeCatalogModule(binding, QString::fromUtf8(body), &error)) {
        appendOutput(error);
        return false;
    }
    return true;
}

bool MainWindow::saveCurrentModule() {
    QWidget* tab = tabs_->currentWidget();
    if (tab != nullptr) {
        if (auto* view = dynamic_cast<FormView*>(tab);
            view != nullptr && view->isExternalEditing()) {
            return view->saveModuleEditor();
        }
    }
    if (tab == nullptr || !moduleBindings_.contains(tab)) {
        return false;
    }
    auto* editor = moduleTabEditors_.value(tab);
    if (editor == nullptr) {
        return false;
    }
    const CatalogModuleBinding binding = moduleBindings_.value(tab);
    QString error;
    if (!writeCatalogModule(binding, editor->toPlainText(), &error)) {
        QMessageBox::warning(this, QStringLiteral("Модуль не сохранён"), error);
        return false;
    }
    editor->document()->setModified(false);
    moduleDirty_[tab] = false;
    updateDesignerActions();
    return true;
}

namespace {

/// Имена справочников конфигурации — цели для типа «Ссылка».
QStringList catalogTargets(const v8::metadata::cf::Configuration& configuration) {
    QStringList names;
    for (const v8::metadata::cf::Category& category : configuration.categories) {
        if (category.typeTitle != u"Справочник") {
            continue;
        }
        for (const v8::metadata::cf::Object& object : category.objects) {
            names << toQString(object.name);
        }
    }
    names.sort();
    return names;
}

/// Цели ссылочного реквизита документа: `Catalog.<имя>` и `Document.<имя>` —
/// документ может ссылаться и на справочник, и на другой документ (ADR-0115).
QStringList documentAttributeTargets(const v8::metadata::cf::Configuration& configuration) {
    QStringList names;
    for (const v8::metadata::cf::Category& category : configuration.categories) {
        if (category.typeTitle != u"Справочник" && category.typeTitle != u"Документ") {
            continue;
        }
        const QString prefix = category.typeTitle == u"Справочник"
                                   ? QStringLiteral("Catalog.")
                                   : QStringLiteral("Document.");
        for (const v8::metadata::cf::Object& object : category.objects) {
            names << prefix + toQString(object.name);
        }
    }
    names.sort();
    return names;
}

/// «СправочникСсылка.Товары» → `Catalog.Товары`, «ДокументСсылка.Оплата» →
/// `Document.Оплата`: обратный путь к имени цели диалога.
QString referenceTargetFromTypeText(const QString& text) {
    const QString catalog = QStringLiteral("СправочникСсылка.");
    const QString document = QStringLiteral("ДокументСсылка.");
    if (text.startsWith(catalog)) {
        return QStringLiteral("Catalog.") + text.mid(catalog.size());
    }
    if (text.startsWith(document)) {
        return QStringLiteral("Document.") + text.mid(document.size());
    }
    return QString();
}

/// «Строка(20)», «Число(10,2)», «Дата», «Булево» → параметры диалога.
bool parseTypeText(const QString& text, v8::metadata::AttributeKind* kind, int* length, int* digits,
                   int* fraction) {
    const QString trimmed = text.trimmed();
    if (trimmed.startsWith(QStringLiteral("Строка"))) {
        *kind = v8::metadata::AttributeKind::String;
        const int open = trimmed.indexOf(QLatin1Char('('));
        const int close = trimmed.indexOf(QLatin1Char(')'));
        if (open >= 0 && close > open) {
            *length = trimmed.mid(open + 1, close - open - 1).toInt();
        }
        return true;
    }
    if (trimmed.startsWith(QStringLiteral("Число"))) {
        *kind = v8::metadata::AttributeKind::Number;
        const int open = trimmed.indexOf(QLatin1Char('('));
        const int close = trimmed.indexOf(QLatin1Char(')'));
        if (open >= 0 && close > open) {
            const QStringList parts = trimmed.mid(open + 1, close - open - 1).split(QLatin1Char(','));
            if (!parts.isEmpty()) {
                *digits = parts[0].trimmed().toInt();
            }
            if (parts.size() > 1) {
                *fraction = parts[1].trimmed().toInt();
            }
        }
        return true;
    }
    if (trimmed == QStringLiteral("Дата")) {
        *kind = v8::metadata::AttributeKind::Date;
        return true;
    }
    if (trimmed == QStringLiteral("Булево")) {
        *kind = v8::metadata::AttributeKind::Boolean;
        return true;
    }
    if (trimmed == QStringLiteral("Ссылка")) {
        // У внешнего объекта тип «Ссылка» хранит только GUID-ы типов: имени
        // конфигурационного типа, как у «СправочникСсылка.X», рядом нет.
        *kind = v8::metadata::AttributeKind::Reference;
        return true;
    }
    if (trimmed.startsWith(QStringLiteral("СправочникСсылка")) ||
        trimmed.startsWith(QStringLiteral("ДокументСсылка"))) {
        *kind = v8::metadata::AttributeKind::Reference;
        return true;
    }
    return false;
}

} // namespace

bool MainWindow::writeAttributeChange(bool add, const QString& catalog,
                                      const v8::metadata::CatalogAttributeDraft& draft,
                                      const v8::metadata::CatalogAttributeUpdate& update,
                                      QString* message, QString* error) {
    // Reader держит файл базы открытым: запись заменяет его целиком (ADR-0024).
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), options,
            &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        *error = toQString(failure);
        return false;
    }
    v8::metadata::AttributeResult result;
    const bool written =
        add ? v8::metadata::addCatalogAttribute(*database, draft, &result, &failure)
            : v8::metadata::updateCatalogAttribute(*database, update, &result, &failure);
    if (!written) {
        database->discard();
        reloadConfigurationSilently();
        *error = toQString(failure);
        return false;
    }
    if (!database->save(&failure)) {
        reloadConfigurationSilently();
        *error = toQString(failure);
        return false;
    }
    // Дерево перечитывается: источник читает неприменённую конфигурацию,
    // поэтому новый реквизит видно сразу (ADR-0030).
    reloadConfigurationSilently();
    *message = QStringLiteral(
                   "Реквизит «%1» (%2) записан в неприменённую конфигурацию. "
                   "Нажмите «Обновить БД» — конфигуратор применит её сам, без 1С.")
                   .arg(toQString(result.name), toQString(result.typeText));
    Q_UNUSED(catalog);
    return true;
}

bool MainWindow::editExternalObject(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (configuration.kind != v8::metadata::cf::ConfigurationKind::ExternalProcessing &&
        configuration.kind != v8::metadata::cf::ConfigurationKind::ExternalReport) {
        return false;
    }
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    const QString kindTitle =
        toQString(std::u16string(v8::metadata::cf::externalKindTitle(
            configuration.kind == v8::metadata::cf::ConfigurationKind::ExternalReport
                ? v8::metadata::cf::ExternalKind::Report
                : v8::metadata::cf::ExternalKind::DataProcessor)));
    ExternalObjectDialog dialog(kindTitle, toQString(object.name), toQString(object.synonym),
                                toQString(object.comment), this);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    if (dialog.name().isEmpty()) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Имя объекта"),
                                 QStringLiteral("Имя не может быть пустым."));
        }
        return false;
    }
    v8::metadata::cf::ExternalObjectUpdate update;
    update.name = dialog.name().toStdU16String();
    update.synonym = dialog.synonym().toStdU16String();
    update.comment = dialog.comment().toStdU16String();
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    const bool written =
        v8::metadata::cf::updateExternalObject(path, update, nullptr, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Внешний объект не сохранён"),
                                 toQString(failure));
        }
        return false;
    }
    appendOutput(QStringLiteral("Свойства внешнего объекта сохранены: %1").arg(dialog.name()));
    statusBar()->showMessage(QStringLiteral("Внешний объект сохранён в файл"));
    return true;
}

namespace {

std::optional<v8::metadata::cf::ExternalValueKind> externalValueKind(
    v8::metadata::AttributeKind kind) {
    switch (kind) {
    case v8::metadata::AttributeKind::String:
        return v8::metadata::cf::ExternalValueKind::String;
    case v8::metadata::AttributeKind::Number:
        return v8::metadata::cf::ExternalValueKind::Number;
    case v8::metadata::AttributeKind::Date:
        return v8::metadata::cf::ExternalValueKind::Date;
    case v8::metadata::AttributeKind::Boolean:
        return v8::metadata::cf::ExternalValueKind::Boolean;
    case v8::metadata::AttributeKind::Reference:
        return v8::metadata::cf::ExternalValueKind::Reference;
    default:
        return std::nullopt;
    }
}

std::vector<std::u16string> attributeReferenceTypes(const QStringList& guids) {
    std::vector<std::u16string> result;
    result.reserve(static_cast<std::size_t>(guids.size()));
    for (const QString& guid : guids) {
        result.push_back(guid.toStdU16String());
    }
    return result;
}

QStringList referenceGuidStrings(const std::vector<std::u16string>& guids) {
    QStringList result;
    for (const std::u16string& guid : guids) {
        result.push_back(QString::fromStdU16String(guid));
    }
    return result;
}

bool sameReferenceTypes(const std::vector<std::u16string>& left,
                        const std::vector<std::u16string>& right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (!v8::base::equalsIgnoreCase(left[i], right[i])) {
            return false;
        }
    }
    return true;
}

v8::metadata::AttributeKind attributeKindFromExternal(v8::metadata::cf::ExternalValueKind kind) {
    switch (kind) {
    case v8::metadata::cf::ExternalValueKind::Number:
        return v8::metadata::AttributeKind::Number;
    case v8::metadata::cf::ExternalValueKind::Date:
        return v8::metadata::AttributeKind::Date;
    case v8::metadata::cf::ExternalValueKind::Boolean:
        return v8::metadata::AttributeKind::Boolean;
    case v8::metadata::cf::ExternalValueKind::Reference:
        return v8::metadata::AttributeKind::Reference;
    case v8::metadata::cf::ExternalValueKind::String:
    default:
        return v8::metadata::AttributeKind::String;
    }
}

const v8::metadata::cf::ExternalAttributeInfo* findExternalAttributeInfo(
    const v8::metadata::cf::ExternalObjectInfo& info, std::u16string_view tabular,
    std::u16string_view name) {
    if (tabular.empty()) {
        for (const v8::metadata::cf::ExternalAttributeInfo& attribute : info.attributes) {
            if (v8::base::equalsIgnoreCase(attribute.name, name)) {
                return &attribute;
            }
        }
        return nullptr;
    }
    for (const v8::metadata::cf::ExternalTabularSectionInfo& section : info.tabularSections) {
        if (!v8::base::equalsIgnoreCase(section.name, tabular)) {
            continue;
        }
        for (const v8::metadata::cf::ExternalAttributeInfo& attribute : section.attributes) {
            if (v8::base::equalsIgnoreCase(attribute.name, name)) {
                return &attribute;
            }
        }
    }
    return nullptr;
}

} // namespace

bool MainWindow::addExternalAttribute(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (configuration.kind != v8::metadata::cf::ConfigurationKind::ExternalProcessing &&
        configuration.kind != v8::metadata::cf::ConfigurationKind::ExternalReport) {
        return false;
    }
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const QString kindTitle =
        toQString(std::u16string(v8::metadata::cf::externalKindTitle(
            configuration.kind == v8::metadata::cf::ConfigurationKind::ExternalReport
                ? v8::metadata::cf::ExternalKind::Report
                : v8::metadata::cf::ExternalKind::DataProcessor)));
    CatalogAttributeDialog dialog(this);
    dialog.setExternalObjectMode(kindTitle);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    const std::optional<v8::metadata::cf::ExternalValueKind> kind =
        externalValueKind(dialog.kind());
    if (!kind.has_value()) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит"),
                                 QStringLiteral("Этот тип реквизита не поддерживается для "
                                                "внешнего объекта."));
        }
        return false;
    }
    v8::metadata::cf::ExternalAttributeDraft draft;
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.comment = dialog.comment().toStdU16String();
    draft.kind = *kind;
    draft.length = static_cast<std::uint32_t>(dialog.length());
    draft.digits = static_cast<std::uint32_t>(dialog.digits());
    draft.fraction = static_cast<std::uint32_t>(dialog.fraction());
    if (*kind == v8::metadata::cf::ExternalValueKind::Reference) {
        draft.referenceTypes = attributeReferenceTypes(dialog.referenceGuids());
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::cf::ExternalAttributeInfo result;
    const bool written =
        v8::metadata::cf::addExternalAttribute(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит не записан"),
                                 toQString(failure));
        }
        return false;
    }
    appendOutput(QStringLiteral("Реквизит добавлен: %1 — %2")
                     .arg(toQString(result.name), toQString(result.typeText)));
    statusBar()->showMessage(QStringLiteral("Реквизит записан в файл"));
    return true;
}

bool MainWindow::addExternalTabularSection(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (configuration.kind != v8::metadata::cf::ConfigurationKind::ExternalProcessing &&
        configuration.kind != v8::metadata::cf::ConfigurationKind::ExternalReport) {
        return false;
    }
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    if (objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return false;
    }
    bool accepted = false;
    const QString name = QInputDialog::getText(
                             this, QStringLiteral("Новая табличная часть"), QStringLiteral("Имя:"),
                             QLineEdit::Normal, QString(), &accepted)
                             .trimmed();
    if (!accepted || name.isEmpty()) {
        return false;
    }
    v8::metadata::cf::ExternalTabularSectionDraft draft;
    draft.name = name.toStdU16String();
    draft.synonym = draft.name;
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    const bool written =
        v8::metadata::cf::addExternalTabularSection(path, draft, nullptr, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Табличная часть не записана"),
                                 toQString(failure));
        }
        return false;
    }
    appendOutput(QStringLiteral("Табличная часть добавлена: %1").arg(name));
    statusBar()->showMessage(QStringLiteral("Табличная часть записана в файл"));
    return true;
}

bool MainWindow::addExternalForm(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (configuration.kind != v8::metadata::cf::ConfigurationKind::ExternalProcessing &&
        configuration.kind != v8::metadata::cf::ConfigurationKind::ExternalReport) {
        return false;
    }
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    if (objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return false;
    }
    bool accepted = false;
    const QString name = QInputDialog::getText(
                             this, QStringLiteral("Новая форма"), QStringLiteral("Имя:"),
                             QLineEdit::Normal, QStringLiteral("Форма"), &accepted)
                             .trimmed();
    if (!accepted || name.isEmpty()) {
        return false;
    }
    v8::metadata::cf::ExternalFormDraft draft;
    draft.name = name.toStdU16String();
    draft.synonym = draft.name;
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::cf::ExternalFormInfo result;
    const bool written = v8::metadata::cf::addExternalForm(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Форма не записана"), toQString(failure));
        }
        return false;
    }
    appendOutput(QStringLiteral("Форма добавлена: %1 [%2]")
                     .arg(toQString(result.name), toQString(result.uuid)));
    statusBar()->showMessage(QStringLiteral("Форма записана в файл"));
    return true;
}

bool MainWindow::addExternalTabularAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                              bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration) || categoryIndex < 0 ||
        categoryIndex >= static_cast<int>(configuration.categories.size()) ||
        objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object =
        configuration.categories[categoryIndex].objects[objectIndex];
    const v8::metadata::cf::Section* tabular =
        object.section(v8::metadata::cf::SectionKind::TabularSections);
    if (tabular == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(tabular->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& selected = tabular->entries[entryIndex];
    const QString tabularName = toQString(selected.name);
    const QString kindTitle =
        toQString(std::u16string(v8::metadata::cf::externalKindTitle(
            configuration.kind == v8::metadata::cf::ConfigurationKind::ExternalReport
                ? v8::metadata::cf::ExternalKind::Report
                : v8::metadata::cf::ExternalKind::DataProcessor)));
    CatalogAttributeDialog dialog(this);
    dialog.setExternalTabularAttributeMode(kindTitle, tabularName);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    const std::optional<v8::metadata::cf::ExternalValueKind> kind =
        externalValueKind(dialog.kind());
    if (!kind.has_value()) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит табличной части"),
                                 QStringLiteral("Этот тип реквизита не поддерживается."));
        }
        return false;
    }
    v8::metadata::cf::ExternalTabularAttributeDraft draft;
    draft.tabular = selected.name;
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.comment = dialog.comment().toStdU16String();
    draft.kind = *kind;
    draft.length = static_cast<std::uint32_t>(dialog.length());
    draft.digits = static_cast<std::uint32_t>(dialog.digits());
    draft.fraction = static_cast<std::uint32_t>(dialog.fraction());
    if (*kind == v8::metadata::cf::ExternalValueKind::Reference) {
        draft.referenceTypes = attributeReferenceTypes(dialog.referenceGuids());
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::cf::ExternalAttributeInfo result;
    const bool written =
        v8::metadata::cf::addExternalTabularAttribute(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ не записан"),
                                 toQString(failure));
        }
        return false;
    }
    appendOutput(QStringLiteral("Реквизит табличной части добавлен: %1 — %2")
                     .arg(toQString(result.name), toQString(result.typeText)));
    statusBar()->showMessage(QStringLiteral("Реквизит табличной части записан в файл"));
    return true;
}

bool MainWindow::addExternalFormAttribute(const QString& formName) {
    if (cfReader_ == nullptr || formName.isEmpty()) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration)) {
        return false;
    }
    CatalogAttributeDialog dialog(this);
    dialog.setExternalFormAttributeMode(formName);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    const bool createField = dialog.addField();
    const std::optional<v8::metadata::cf::ExternalValueKind> kind =
        externalValueKind(dialog.kind());
    if (!kind.has_value()) {
        QMessageBox::warning(this, QStringLiteral("Реквизит формы"),
                             QStringLiteral("Этот тип реквизита не поддерживается."));
        return false;
    }
    v8::metadata::cf::ExternalFormAttributeDraft draft;
    draft.form = formName.toStdU16String();
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.kind = *kind;
    draft.length = static_cast<std::uint32_t>(dialog.length());
    draft.digits = static_cast<std::uint32_t>(dialog.digits());
    draft.fraction = static_cast<std::uint32_t>(dialog.fraction());
    if (*kind == v8::metadata::cf::ExternalValueKind::Reference) {
        draft.referenceTypes = attributeReferenceTypes(dialog.referenceGuids());
    }
    QString moduleError;
    if (!flushOpenFormModuleBeforeWrite(formName, &moduleError)) {
        appendOutput(moduleError);
        QMessageBox::warning(this, QStringLiteral("Реквизит формы не записан"),
                             moduleError);
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::cf::ExternalFormAttributeInfo result;
    const bool written =
        v8::metadata::cf::addExternalFormAttribute(path, draft, &result, &failure);
    bool fieldWritten = true;
    std::u16string fieldName;
    if (written && createField) {
        failure.clear();
        v8::metadata::cf::ExternalFormFieldDraft fieldDraft;
        fieldDraft.form = formName.toStdU16String();
        fieldDraft.attribute = result.name;
        v8::metadata::cf::ExternalFormFieldInfo fieldResult;
        fieldWritten = v8::metadata::cf::addExternalFormField(path, fieldDraft, &fieldResult,
                                                              &failure);
        if (fieldWritten) {
            fieldName = fieldResult.name;
        }
    }
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        QMessageBox::warning(this, QStringLiteral("Реквизит формы не записан"),
                             toQString(failure));
        return false;
    }
    if (!fieldWritten) {
        refreshOpenFormView(result.formUuid, formName, QString());
        appendOutput(QStringLiteral("Реквизит формы добавлен: %1 — %2")
                         .arg(toQString(result.name), toQString(result.typeText)));
        appendOutput(QStringLiteral("Поле ввода не создано: %1").arg(toQString(failure)));
        QMessageBox::warning(this, QStringLiteral("Поле ввода не создано"),
                             QStringLiteral("Реквизит формы записан, но поле ввода создать "
                                            "не удалось:\n\n%1")
                                 .arg(toQString(failure)));
        if (FormView* view =
                dynamic_cast<FormView*>(contentTabs_.value(
                    toQString(result.formUuid) + QStringLiteral(".0")))) {
            view->showAttributesTab();
        }
        return true;
    }
    // Открытая вкладка формы остаётся жить в contentTabs_: перечитываем её
    // payload и снова применяем модель, чтобы строка появилась в «Реквизитах».
    refreshOpenFormView(result.formUuid, formName, toQString(fieldName));
    FormView* view = dynamic_cast<FormView*>(
        contentTabs_.value(toQString(result.formUuid) + QStringLiteral(".0")));
    if (view != nullptr) {
        if (fieldName.empty()) {
            view->showAttributesTab();
        } else {
            // Реквизит добавлен вместе с полем: показываем само поле, а не
            // только строку в таблице реквизитов.
            view->showFormTab();
            view->selectFormItem(toQString(fieldName));
        }
    }
    updateDocumentPanels();
    appendOutput(QStringLiteral("Реквизит формы добавлен: %1 — %2")
                     .arg(toQString(result.name), toQString(result.typeText)));
    if (!fieldName.empty()) {
        appendOutput(QStringLiteral("Поле ввода добавлено: %1").arg(toQString(fieldName)));
    }
    statusBar()->showMessage(QStringLiteral("Реквизит формы записан в файл"));
    return true;
}

bool MainWindow::addExternalFormFieldInteractive(const QString& formName) {
    if (cfReader_ == nullptr || formName.isEmpty()) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration)) {
        return false;
    }
    v8::metadata::cf::Object* object = nullptr;
    for (v8::metadata::cf::Category& category : configuration.categories) {
        for (v8::metadata::cf::Object& candidate : category.objects) {
            if (candidate.rootObject) {
                object = &candidate;
                break;
            }
        }
        if (object != nullptr) {
            break;
        }
    }
    if (object == nullptr) {
        return false;
    }
    if (object->sections.empty()) {
        cfReader_->loadSections(*object);
    }

    struct Choice {
        QString label;
        v8::metadata::cf::ExternalFormFieldSource source;
        QString attribute;
        QString tabular;
    };
    std::vector<Choice> choices;
    if (const v8::metadata::cf::Section* attributes =
            object->section(v8::metadata::cf::SectionKind::Attributes)) {
        for (const v8::metadata::cf::Entry& entry : attributes->entries) {
            Choice choice;
            choice.label = QStringLiteral("%1 — реквизит объекта (%2)")
                               .arg(toQString(entry.name), toQString(entry.typeText));
            choice.source = v8::metadata::cf::ExternalFormFieldSource::ObjectAttribute;
            choice.attribute = toQString(entry.name);
            choices.push_back(choice);
        }
    }
    if (const v8::metadata::cf::Section* tabular =
            object->section(v8::metadata::cf::SectionKind::TabularSections)) {
        for (const v8::metadata::cf::Entry& section : tabular->entries) {
            for (const v8::metadata::cf::Entry& column : section.children) {
                Choice choice;
                choice.label = QStringLiteral("%1.%2 — колонка табличной части")
                                   .arg(toQString(section.name), toQString(column.name));
                choice.source = v8::metadata::cf::ExternalFormFieldSource::TabularColumn;
                choice.attribute = toQString(column.name);
                choice.tabular = toQString(section.name);
                choices.push_back(choice);
            }
        }
    }
    if (choices.empty()) {
        QMessageBox::information(
            this, QStringLiteral("Поле на форме"),
            QStringLiteral("У внешнего объекта нет реквизитов и колонок табличных частей, "
                           "которые можно вывести полем."));
        return false;
    }
    QStringList labels;
    for (const Choice& choice : choices) {
        labels.push_back(choice.label);
    }
    bool accepted = false;
    const QString selected = QInputDialog::getItem(
        this, QStringLiteral("Поле на форме"),
        QStringLiteral("Что вывести полем ввода на форму «%1»?").arg(formName), labels, 0,
        false, &accepted);
    if (!accepted || selected.isEmpty()) {
        return false;
    }
    const int index = labels.indexOf(selected);
    if (index < 0 || index >= static_cast<int>(choices.size())) {
        return false;
    }
    const Choice& choice = choices[static_cast<std::size_t>(index)];
    v8::metadata::cf::ExternalFormFieldDraft draft;
    draft.form = formName.toStdU16String();
    draft.source = choice.source;
    draft.attribute = choice.attribute.toStdU16String();
    draft.tabular = choice.tabular.toStdU16String();
    QString moduleError;
    if (!flushOpenFormModuleBeforeWrite(formName, &moduleError)) {
        appendOutput(moduleError);
        QMessageBox::warning(this, QStringLiteral("Поле не добавлено на форму"), moduleError);
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::cf::ExternalFormFieldInfo result;
    const bool written =
        v8::metadata::cf::addExternalFormField(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        QMessageBox::warning(this, QStringLiteral("Поле не добавлено на форму"),
                             toQString(failure));
        return false;
    }
    refreshOpenFormView(result.formUuid, formName, toQString(result.name));
    if (FormView* view = dynamic_cast<FormView*>(
            contentTabs_.value(toQString(result.formUuid) + QStringLiteral(".0")))) {
        view->showFormTab();
        view->selectFormItem(toQString(result.name));
    }
    updateDocumentPanels();
    appendOutput(QStringLiteral("Поле ввода добавлено на форму: %1 — %2 «%3»")
                     .arg(toQString(result.name), toQString(result.attribute),
                          toQString(result.title)));
    statusBar()->showMessage(QStringLiteral("Поле добавлено на форму внешнего объекта"));
    return true;
}

namespace {

QString externalOwnerTitle(const v8::metadata::cf::Configuration& configuration) {
    return toQString(std::u16string(
        v8::metadata::cf::externalKindTitle(
            configuration.kind == v8::metadata::cf::ConfigurationKind::ExternalReport
                ? v8::metadata::cf::ExternalKind::Report
                : v8::metadata::cf::ExternalKind::DataProcessor)));
}

bool parseExternalPrimitiveType(const v8::metadata::cf::Entry& entry,
                                v8::metadata::AttributeKind* kind, int* length,
                                int* digits, int* fraction) {
    return parseTypeText(toQString(entry.typeText), kind, length, digits, fraction);
}

} // namespace

bool MainWindow::editExternalAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                       bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration) || categoryIndex < 0 ||
        categoryIndex >= static_cast<int>(configuration.categories.size()) ||
        objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object =
        configuration.categories[categoryIndex].objects[objectIndex];
    const v8::metadata::cf::Section* attributes =
        object.section(v8::metadata::cf::SectionKind::Attributes);
    if (attributes == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(attributes->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = attributes->entries[entryIndex];
    v8::metadata::AttributeKind kind = v8::metadata::AttributeKind::String;
    int length = 20;
    int digits = 10;
    int fraction = 2;
    if (!parseExternalPrimitiveType(entry, &kind, &length, &digits, &fraction) ||
        !externalValueKind(kind).has_value()) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит"),
                                 QStringLiteral("Тип реквизита «%1» не поддерживается правкой.")
                                     .arg(toQString(entry.typeText)));
        }
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    // У ссылочного реквизита тип задан набором GUID-ов: прочитать их можно
    // только из самого внешнего объекта.
    std::vector<std::u16string> existingReferenceTypes;
    if (kind == v8::metadata::AttributeKind::Reference) {
        v8::metadata::cf::ExternalObjectInfo info;
        std::u16string readFailure;
        const v8::metadata::cf::ExternalAttributeInfo* attributeInfo = nullptr;
        if (v8::metadata::cf::readExternalObject(path, &info, &readFailure)) {
            attributeInfo = findExternalAttributeInfo(info, std::u16string_view(), entry.name);
        } else {
            appendOutput(toQString(readFailure));
        }
        if (attributeInfo == nullptr) {
            if (interactive) {
                QMessageBox::warning(
                    this, QStringLiteral("Реквизит"),
                    QStringLiteral("Не удалось прочитать типы ссылки реквизита «%1».")
                        .arg(toQString(entry.name)));
            }
            return false;
        }
        existingReferenceTypes = attributeInfo->referenceTypes;
    }

    CatalogAttributeDialog dialog(this);
    dialog.setExisting(toQString(entry.name), kind, length, digits, fraction,
                       toQString(entry.synonym), toQString(entry.comment));
    dialog.setExternalObjectMode(externalOwnerTitle(configuration));
    if (kind == v8::metadata::AttributeKind::Reference) {
        dialog.setExternalReferenceGuids(referenceGuidStrings(existingReferenceTypes));
    }
    dialog.setWindowTitle(QStringLiteral("Свойства реквизита"));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    const std::optional<v8::metadata::cf::ExternalValueKind> selectedKind =
        externalValueKind(dialog.kind());
    if (!selectedKind.has_value()) {
        QMessageBox::warning(this, QStringLiteral("Реквизит"),
                             QStringLiteral("Этот тип реквизита не поддерживается."));
        return false;
    }
    v8::metadata::cf::ExternalAttributeUpdate update;
    update.name = entry.name;
    if (dialog.name().toStdU16String() != entry.name) {
        update.newName = dialog.name().toStdU16String();
    }
    if (dialog.synonym().toStdU16String() != entry.synonym) {
        update.synonym = dialog.synonym().toStdU16String();
    }
    if (dialog.comment().toStdU16String() != entry.comment) {
        update.comment = dialog.comment().toStdU16String();
    }
    if (dialog.kind() != kind || dialog.length() != length || dialog.digits() != digits ||
        dialog.fraction() != fraction) {
        update.kind = *selectedKind;
        update.length = static_cast<std::uint32_t>(dialog.length());
        update.digits = static_cast<std::uint32_t>(dialog.digits());
        update.fraction = static_cast<std::uint32_t>(dialog.fraction());
    }
    const std::vector<std::u16string> selectedReferenceTypes =
        *selectedKind == v8::metadata::cf::ExternalValueKind::Reference
            ? attributeReferenceTypes(dialog.referenceGuids())
            : std::vector<std::u16string>();
    if (*selectedKind == v8::metadata::cf::ExternalValueKind::Reference &&
        (kind != v8::metadata::AttributeKind::Reference ||
         !sameReferenceTypes(existingReferenceTypes, selectedReferenceTypes))) {
        update.referenceTypes = selectedReferenceTypes;
    }
    if (!update.newName.has_value() && !update.synonym.has_value() &&
        !update.comment.has_value() && !update.kind.has_value() &&
        !update.referenceTypes.has_value()) {
        statusBar()->showMessage(QStringLiteral("Реквизит не изменён"), 5000);
        return false;
    }
    cfReader_.reset();
    std::u16string failure;
    const bool written =
        v8::metadata::cf::updateExternalAttribute(path, update, nullptr, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит не записан"),
                                 toQString(failure));
        }
        return false;
    }
    appendOutput(QStringLiteral("Реквизит изменён: %1").arg(dialog.name()));
    statusBar()->showMessage(QStringLiteral("Реквизит записан в файл"));
    return true;
}

bool MainWindow::removeExternalAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                         bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration) || categoryIndex < 0 ||
        categoryIndex >= static_cast<int>(configuration.categories.size()) ||
        objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object =
        configuration.categories[categoryIndex].objects[objectIndex];
    const v8::metadata::cf::Section* attributes =
        object.section(v8::metadata::cf::SectionKind::Attributes);
    if (attributes == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(attributes->entries.size())) {
        return false;
    }
    const QString name = toQString(attributes->entries[entryIndex].name);
    if (interactive &&
        QMessageBox::question(
            this, QStringLiteral("Удалить реквизит"),
            QStringLiteral("Удалить реквизит «%1» из внешнего объекта?\n\n"
                           "Если он используется в формах, ссылки будут очищены только "
                           "после отдельного подтверждения.")
                .arg(name)) != QMessageBox::Yes) {
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    std::vector<v8::metadata::cf::ExternalReferenceInfo> references;
    v8::metadata::cf::ExternalRemoveOptions options;
    options.references = &references;
    cfReader_.reset();
    std::u16string failure;
    bool written = v8::metadata::cf::removeExternalAttribute(
        path, name.toStdU16String(), options, &failure);
    reloadConfigurationSilently();
    bool cleared = false;
    if (!written && interactive && !references.empty()) {
        if (QMessageBox::question(
                this, QStringLiteral("Очистить ссылки"),
                toQString(failure) +
                    QStringLiteral("\n\nОчистить ссылки в формах и copyinfo и удалить?")) !=
            QMessageBox::Yes) {
            appendOutput(toQString(failure));
            return false;
        }
        QString moduleError;
        if (!flushOpenFormModulesBeforeWrite(&moduleError)) {
            appendOutput(moduleError);
            QMessageBox::warning(this, QStringLiteral("Очистить ссылки"), moduleError);
            return false;
        }
        references.clear();
        options.clearReferences = true;
        failure.clear();
        cfReader_.reset();
        written = v8::metadata::cf::removeExternalAttribute(
            path, name.toStdU16String(), options, &failure);
        reloadConfigurationSilently();
        cleared = written && !references.empty();
    }
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит не удалён"),
                                 toQString(failure));
        }
        return false;
    }
    if (cleared) {
        refreshOpenExternalFormViews();
    }
    appendOutput(QStringLiteral("Реквизит удалён: %1%2")
                     .arg(name, cleared ? QStringLiteral(" (ссылки очищены)") : QString()));
    statusBar()->showMessage(QStringLiteral("Реквизит удалён из файла"));
    return true;
}

bool MainWindow::editExternalTabularSection(int categoryIndex, int objectIndex, int entryIndex,
                                            bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration) || categoryIndex < 0 ||
        categoryIndex >= static_cast<int>(configuration.categories.size()) ||
        objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object =
        configuration.categories[categoryIndex].objects[objectIndex];
    const v8::metadata::cf::Section* tabular =
        object.section(v8::metadata::cf::SectionKind::TabularSections);
    if (tabular == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(tabular->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = tabular->entries[entryIndex];
    ExternalObjectDialog dialog(QStringLiteral("табличная часть «%1»").arg(toQString(entry.name)),
                                toQString(entry.name), toQString(entry.synonym),
                                toQString(entry.comment), this);
    dialog.setWindowTitle(QStringLiteral("Свойства табличной части"));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::cf::ExternalTabularSectionUpdate update;
    update.name = entry.name;
    if (dialog.name().toStdU16String() != entry.name) {
        update.newName = dialog.name().toStdU16String();
    }
    if (dialog.synonym().toStdU16String() != entry.synonym) {
        update.synonym = dialog.synonym().toStdU16String();
    }
    if (dialog.comment().toStdU16String() != entry.comment) {
        update.comment = dialog.comment().toStdU16String();
    }
    if (!update.newName.has_value() && !update.synonym.has_value() &&
        !update.comment.has_value()) {
        statusBar()->showMessage(QStringLiteral("Табличная часть не изменена"), 5000);
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    const bool written =
        v8::metadata::cf::updateExternalTabularSection(path, update, nullptr, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Табличная часть не записана"),
                                 toQString(failure));
        }
        return false;
    }
    appendOutput(QStringLiteral("Табличная часть изменена: %1").arg(dialog.name()));
    statusBar()->showMessage(QStringLiteral("Табличная часть записана в файл"));
    return true;
}

bool MainWindow::removeExternalTabularSection(int categoryIndex, int objectIndex,
                                              int entryIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration) || categoryIndex < 0 ||
        categoryIndex >= static_cast<int>(configuration.categories.size()) ||
        objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object =
        configuration.categories[categoryIndex].objects[objectIndex];
    const v8::metadata::cf::Section* tabular =
        object.section(v8::metadata::cf::SectionKind::TabularSections);
    if (tabular == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(tabular->entries.size())) {
        return false;
    }
    const QString name = toQString(tabular->entries[entryIndex].name);
    if (interactive &&
        QMessageBox::question(
            this, QStringLiteral("Удалить табличную часть"),
            QStringLiteral("Удалить табличную часть «%1»?\n\n"
                           "Если она используется в формах, ссылки будут очищены только "
                           "после отдельного подтверждения.")
                .arg(name)) != QMessageBox::Yes) {
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    std::vector<v8::metadata::cf::ExternalReferenceInfo> references;
    v8::metadata::cf::ExternalRemoveOptions options;
    options.references = &references;
    cfReader_.reset();
    std::u16string failure;
    bool written = v8::metadata::cf::removeExternalTabularSection(
        path, name.toStdU16String(), options, &failure);
    reloadConfigurationSilently();
    bool cleared = false;
    if (!written && interactive && !references.empty()) {
        if (QMessageBox::question(
                this, QStringLiteral("Очистить ссылки"),
                toQString(failure) +
                    QStringLiteral("\n\nОчистить ссылки в формах и copyinfo и удалить?")) !=
            QMessageBox::Yes) {
            appendOutput(toQString(failure));
            return false;
        }
        QString moduleError;
        if (!flushOpenFormModulesBeforeWrite(&moduleError)) {
            appendOutput(moduleError);
            QMessageBox::warning(this, QStringLiteral("Очистить ссылки"), moduleError);
            return false;
        }
        references.clear();
        options.clearReferences = true;
        failure.clear();
        cfReader_.reset();
        written = v8::metadata::cf::removeExternalTabularSection(
            path, name.toStdU16String(), options, &failure);
        reloadConfigurationSilently();
        cleared = written && !references.empty();
    }
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Табличная часть не удалена"),
                                 toQString(failure));
        }
        return false;
    }
    if (cleared) {
        refreshOpenExternalFormViews();
    }
    appendOutput(QStringLiteral("Табличная часть удалена: %1%2")
                     .arg(name, cleared ? QStringLiteral(" (ссылки очищены)") : QString()));
    statusBar()->showMessage(QStringLiteral("Табличная часть удалена из файла"));
    return true;
}

bool MainWindow::editExternalTabularAttribute(int categoryIndex, int objectIndex,
                                              int entryIndex, int childIndex,
                                              bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration) || categoryIndex < 0 ||
        categoryIndex >= static_cast<int>(configuration.categories.size()) ||
        objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object =
        configuration.categories[categoryIndex].objects[objectIndex];
    const v8::metadata::cf::Section* tabular =
        object.section(v8::metadata::cf::SectionKind::TabularSections);
    if (tabular == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(tabular->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& section = tabular->entries[entryIndex];
    if (childIndex < 0 || childIndex >= static_cast<int>(section.children.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = section.children[childIndex];
    v8::metadata::AttributeKind kind = v8::metadata::AttributeKind::String;
    int length = 20;
    int digits = 10;
    int fraction = 2;
    if (!parseExternalPrimitiveType(entry, &kind, &length, &digits, &fraction) ||
        !externalValueKind(kind).has_value()) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит табличной части"),
                                 QStringLiteral("Тип реквизита «%1» не поддерживается правкой.")
                                     .arg(toQString(entry.typeText)));
        }
        return false;
    }
    const QString sectionName = toQString(section.name);
    const std::filesystem::path path(cfPath_.toStdU16String());
    std::vector<std::u16string> existingReferenceTypes;
    if (kind == v8::metadata::AttributeKind::Reference) {
        v8::metadata::cf::ExternalObjectInfo info;
        std::u16string readFailure;
        const v8::metadata::cf::ExternalAttributeInfo* attributeInfo = nullptr;
        if (v8::metadata::cf::readExternalObject(path, &info, &readFailure)) {
            attributeInfo = findExternalAttributeInfo(info, section.name, entry.name);
        } else {
            appendOutput(toQString(readFailure));
        }
        if (attributeInfo == nullptr) {
            if (interactive) {
                QMessageBox::warning(
                    this, QStringLiteral("Реквизит табличной части"),
                    QStringLiteral("Не удалось прочитать типы ссылки реквизита «%1».")
                        .arg(toQString(entry.name)));
            }
            return false;
        }
        existingReferenceTypes = attributeInfo->referenceTypes;
    }
    CatalogAttributeDialog dialog(this);
    dialog.setExisting(toQString(entry.name), kind, length, digits, fraction,
                       toQString(entry.synonym), toQString(entry.comment));
    dialog.setExternalTabularAttributeMode(externalOwnerTitle(configuration), sectionName);
    if (kind == v8::metadata::AttributeKind::Reference) {
        dialog.setExternalReferenceGuids(referenceGuidStrings(existingReferenceTypes));
    }
    dialog.setWindowTitle(QStringLiteral("Свойства реквизита ТЧ"));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    const std::optional<v8::metadata::cf::ExternalValueKind> selectedKind =
        externalValueKind(dialog.kind());
    if (!selectedKind.has_value()) {
        QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ"),
                             QStringLiteral("Этот тип реквизита не поддерживается."));
        return false;
    }
    v8::metadata::cf::ExternalTabularAttributeUpdate update;
    update.tabular = section.name;
    update.name = entry.name;
    if (dialog.name().toStdU16String() != entry.name) {
        update.newName = dialog.name().toStdU16String();
    }
    if (dialog.synonym().toStdU16String() != entry.synonym) {
        update.synonym = dialog.synonym().toStdU16String();
    }
    if (dialog.comment().toStdU16String() != entry.comment) {
        update.comment = dialog.comment().toStdU16String();
    }
    if (dialog.kind() != kind || dialog.length() != length || dialog.digits() != digits ||
        dialog.fraction() != fraction) {
        update.kind = *selectedKind;
        update.length = static_cast<std::uint32_t>(dialog.length());
        update.digits = static_cast<std::uint32_t>(dialog.digits());
        update.fraction = static_cast<std::uint32_t>(dialog.fraction());
    }
    const std::vector<std::u16string> selectedReferenceTypes =
        *selectedKind == v8::metadata::cf::ExternalValueKind::Reference
            ? attributeReferenceTypes(dialog.referenceGuids())
            : std::vector<std::u16string>();
    if (*selectedKind == v8::metadata::cf::ExternalValueKind::Reference &&
        (kind != v8::metadata::AttributeKind::Reference ||
         !sameReferenceTypes(existingReferenceTypes, selectedReferenceTypes))) {
        update.referenceTypes = selectedReferenceTypes;
    }
    if (!update.newName.has_value() && !update.synonym.has_value() &&
        !update.comment.has_value() && !update.kind.has_value() &&
        !update.referenceTypes.has_value()) {
        statusBar()->showMessage(QStringLiteral("Реквизит ТЧ не изменён"), 5000);
        return false;
    }
    cfReader_.reset();
    std::u16string failure;
    const bool written =
        v8::metadata::cf::updateExternalTabularAttribute(path, update, nullptr, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ не записан"),
                                 toQString(failure));
        }
        return false;
    }
    appendOutput(QStringLiteral("Реквизит табличной части изменён: %1").arg(dialog.name()));
    statusBar()->showMessage(QStringLiteral("Реквизит табличной части записан в файл"));
    return true;
}

bool MainWindow::removeExternalTabularAttribute(int categoryIndex, int objectIndex,
                                                int entryIndex, int childIndex,
                                                bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration) || categoryIndex < 0 ||
        categoryIndex >= static_cast<int>(configuration.categories.size()) ||
        objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object =
        configuration.categories[categoryIndex].objects[objectIndex];
    const v8::metadata::cf::Section* tabular =
        object.section(v8::metadata::cf::SectionKind::TabularSections);
    if (tabular == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(tabular->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& section = tabular->entries[entryIndex];
    if (childIndex < 0 || childIndex >= static_cast<int>(section.children.size())) {
        return false;
    }
    const QString name = toQString(section.children[childIndex].name);
    const QString sectionName = toQString(section.name);
    if (interactive &&
        QMessageBox::question(
            this, QStringLiteral("Удалить реквизит табличной части"),
            QStringLiteral("Удалить реквизит «%1» из табличной части «%2»?\n\n"
                           "Если он используется в формах, ссылки будут очищены только "
                           "после отдельного подтверждения.")
                .arg(name, sectionName)) != QMessageBox::Yes) {
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    std::vector<v8::metadata::cf::ExternalReferenceInfo> references;
    v8::metadata::cf::ExternalRemoveOptions options;
    options.references = &references;
    cfReader_.reset();
    std::u16string failure;
    bool written = v8::metadata::cf::removeExternalTabularAttribute(
        path, sectionName.toStdU16String(), name.toStdU16String(), options, &failure);
    reloadConfigurationSilently();
    bool cleared = false;
    if (!written && interactive && !references.empty()) {
        if (QMessageBox::question(
                this, QStringLiteral("Очистить ссылки"),
                toQString(failure) +
                    QStringLiteral("\n\nОчистить ссылки в формах и copyinfo и удалить?")) !=
            QMessageBox::Yes) {
            appendOutput(toQString(failure));
            return false;
        }
        QString moduleError;
        if (!flushOpenFormModulesBeforeWrite(&moduleError)) {
            appendOutput(moduleError);
            QMessageBox::warning(this, QStringLiteral("Очистить ссылки"), moduleError);
            return false;
        }
        references.clear();
        options.clearReferences = true;
        failure.clear();
        cfReader_.reset();
        written = v8::metadata::cf::removeExternalTabularAttribute(
            path, sectionName.toStdU16String(), name.toStdU16String(), options, &failure);
        reloadConfigurationSilently();
        cleared = written && !references.empty();
    }
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ не удалён"),
                                 toQString(failure));
        }
        return false;
    }
    if (cleared) {
        refreshOpenExternalFormViews();
    }
    appendOutput(QStringLiteral("Реквизит табличной части удалён: %1%2")
                     .arg(name, cleared ? QStringLiteral(" (ссылки очищены)") : QString()));
    statusBar()->showMessage(QStringLiteral("Реквизит табличной части удалён из файла"));
    return true;
}

bool MainWindow::editExternalForm(int categoryIndex, int objectIndex, int entryIndex,
                                  bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration) || categoryIndex < 0 ||
        categoryIndex >= static_cast<int>(configuration.categories.size()) ||
        objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object =
        configuration.categories[categoryIndex].objects[objectIndex];
    const v8::metadata::cf::Section* forms =
        object.section(v8::metadata::cf::SectionKind::Forms);
    if (forms == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(forms->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = forms->entries[entryIndex];
    ExternalObjectDialog dialog(QStringLiteral("форма «%1»").arg(toQString(entry.name)),
                                toQString(entry.name), toQString(entry.synonym),
                                toQString(entry.comment), this);
    dialog.setWindowTitle(QStringLiteral("Свойства формы"));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::cf::ExternalFormUpdate update;
    update.name = entry.name;
    if (dialog.name().toStdU16String() != entry.name) {
        update.newName = dialog.name().toStdU16String();
    }
    if (dialog.synonym().toStdU16String() != entry.synonym) {
        update.synonym = dialog.synonym().toStdU16String();
    }
    if (dialog.comment().toStdU16String() != entry.comment) {
        update.comment = dialog.comment().toStdU16String();
    }
    if (!update.newName.has_value() && !update.synonym.has_value() &&
        !update.comment.has_value()) {
        statusBar()->showMessage(QStringLiteral("Форма не изменена"), 5000);
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    const bool written =
        v8::metadata::cf::updateExternalForm(path, update, nullptr, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Форма не записана"),
                                 toQString(failure));
        }
        return false;
    }
    appendOutput(QStringLiteral("Форма изменена: %1").arg(dialog.name()));
    statusBar()->showMessage(QStringLiteral("Форма записана в файл"));
    return true;
}

bool MainWindow::editExternalTemplate(int categoryIndex, int objectIndex, int entryIndex,
                                      bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration) || categoryIndex < 0 ||
        categoryIndex >= static_cast<int>(configuration.categories.size()) || objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = configuration.categories[categoryIndex].objects[objectIndex];
    const v8::metadata::cf::Section* templates =
        object.section(v8::metadata::cf::SectionKind::Templates);
    if (templates == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(templates->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = templates->entries[entryIndex];
    const std::u16string oldName = entry.name;
    const std::u16string oldSynonym = entry.synonym;
    const std::u16string oldComment = entry.comment;
    const std::u16string ownerKind = object.typeTitle;
    const std::u16string ownerName = object.name;
    const QString templateKey = entry.guid.empty()
                                    ? QString()
                                    : toQString(v8::metadata::cf::referencePayloadName(entry.guid));

    ExternalObjectDialog dialog(QStringLiteral("макет «%1»").arg(toQString(entry.name)),
                                toQString(entry.name), toQString(entry.synonym),
                                toQString(entry.comment), this);
    dialog.setWindowTitle(QStringLiteral("Свойства макета"));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::cf::ExternalTemplateUpdate update;
    update.name = oldName;
    if (dialog.name().toStdU16String() != oldName) {
        update.newName = dialog.name().toStdU16String();
    }
    if (dialog.synonym().toStdU16String() != oldSynonym) {
        update.synonym = dialog.synonym().toStdU16String();
    }
    if (dialog.comment().toStdU16String() != oldComment) {
        update.comment = dialog.comment().toStdU16String();
    }
    if (!update.newName.has_value() && !update.synonym.has_value() && !update.comment.has_value()) {
        statusBar()->showMessage(QStringLiteral("Макет не изменён"), 5000);
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::cf::ExternalTemplateInfo changed;
    const bool written = v8::metadata::cf::updateExternalTemplate(path, update, &changed, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Макет не записан"), toQString(failure));
        }
        return false;
    }
    if (changed.name != oldName) {
        // Открытый редактор помнит имя макета в BaseTemplateRef: без обновления
        // следующее сохранение искало бы прежнее имя и не находило его.
        for (auto it = baseTemplates_.begin(); it != baseTemplates_.end(); ++it) {
            BaseTemplateRef& ref = it.value();
            if (ref.external && ref.kind == ownerKind && ref.ownerName == ownerName &&
                ref.name == oldName) {
                ref.name = changed.name;
                it.key()->setTitle(toQString(changed.name));
            }
        }
        // Нетабличный макет открыт страницей просмотра, а не редактором MXL:
        // у неё нет BaseTemplateRef, но заголовок вкладки тоже должен обновиться.
        if (!templateKey.isEmpty()) {
            QWidget* tab = contentTabs_.value(templateKey);
            if (tab != nullptr && !mxlEditors_.contains(tab)) {
                const int index = tabs_->indexOf(tab);
                if (index >= 0) {
                    const QString title = toQString(changed.name);
                    tabs_->setTabText(index, title);
                    tabs_->setTabToolTip(index,
                                         QStringLiteral("%1\nЭлемент: %2").arg(title, templateKey));
                }
            }
        }
    }
    appendOutput(QStringLiteral("Макет изменён: %1").arg(toQString(changed.name)));
    statusBar()->showMessage(QStringLiteral("Макет записан в файл"));
    return true;
}

bool MainWindow::setExternalFormDefault(int categoryIndex, int objectIndex, int entryIndex,
                                        bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration) || categoryIndex < 0 ||
        categoryIndex >= static_cast<int>(configuration.categories.size()) ||
        objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object =
        configuration.categories[categoryIndex].objects[objectIndex];
    const v8::metadata::cf::Section* forms =
        object.section(v8::metadata::cf::SectionKind::Forms);
    if (forms == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(forms->entries.size())) {
        return false;
    }
    const QString name = toQString(forms->entries[entryIndex].name);
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    const bool written =
        v8::metadata::cf::setExternalFormDefault(path, name.toStdU16String(), &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Основная форма не назначена"),
                                 toQString(failure));
        }
        return false;
    }
    appendOutput(QStringLiteral("Основная форма: %1").arg(name));
    statusBar()->showMessage(QStringLiteral("Основная форма назначена"));
    return true;
}

bool MainWindow::removeExternalForm(int categoryIndex, int objectIndex, int entryIndex,
                                    bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration) || categoryIndex < 0 ||
        categoryIndex >= static_cast<int>(configuration.categories.size()) ||
        objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object =
        configuration.categories[categoryIndex].objects[objectIndex];
    const v8::metadata::cf::Section* forms =
        object.section(v8::metadata::cf::SectionKind::Forms);
    if (forms == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(forms->entries.size())) {
        return false;
    }
    const QString name = toQString(forms->entries[entryIndex].name);
    const std::u16string defaultFormUuid = externalDefaultFormUuid(cfPath_);
    const bool isDefaultForm =
        !defaultFormUuid.empty() &&
        v8::base::equalsIgnoreCase(defaultFormUuid, forms->entries[entryIndex].guid);
    QString question = QStringLiteral("Удалить форму «%1» из внешнего объекта?").arg(name);
    if (isDefaultForm) {
        question += QStringLiteral(
            "\n\nЭто основная форма. После удаления у внешнего объекта не будет основной формы.");
    }
    if (interactive &&
        QMessageBox::question(this, QStringLiteral("Удалить форму"), question) !=
            QMessageBox::Yes) {
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    const bool written =
        v8::metadata::cf::removeExternalForm(path, name.toStdU16String(), &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Форма не удалена"),
                                 toQString(failure));
        }
        return false;
    }
    appendOutput(QStringLiteral("Форма удалена: %1").arg(name));
    statusBar()->showMessage(QStringLiteral("Форма удалена из файла"));
    return true;
}

bool MainWindow::addExternalFormTableToForm(const QString& formName,
                                            const QString& tabularName) {
    if (cfReader_ == nullptr || formName.isEmpty() || tabularName.isEmpty()) {
        return false;
    }
    QString moduleError;
    if (!flushOpenFormModuleBeforeWrite(formName, &moduleError)) {
        appendOutput(moduleError);
        QMessageBox::warning(this, QStringLiteral("Табличная часть не добавлена на форму"),
                             moduleError);
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::cf::ExternalFormTableDraft draft;
    draft.form = formName.toStdU16String();
    draft.tabularSection = tabularName.toStdU16String();
    v8::metadata::cf::ExternalFormTableInfo result;
    const bool written =
        v8::metadata::cf::addExternalFormTable(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        QMessageBox::warning(this, QStringLiteral("Табличная часть не добавлена на форму"),
                             toQString(failure));
        return false;
    }
    refreshOpenFormView(result.formUuid, formName, toQString(result.name));
    if (FormView* view = dynamic_cast<FormView*>(
            contentTabs_.value(toQString(result.formUuid) + QStringLiteral(".0")))) {
        view->showFormTab();
        view->selectFormItem(toQString(result.name));
    }
    updateDocumentPanels();
    appendOutput(QStringLiteral("Табличная часть «%1» добавлена на форму «%2» таблицей «%3» "
                                "(колонок: %4).")
                     .arg(tabularName, formName, toQString(result.name))
                     .arg(static_cast<qulonglong>(result.columns.size())));
    statusBar()->showMessage(QStringLiteral("Таблица добавлена на форму внешнего объекта"));
    return true;
}

bool MainWindow::addExternalTabularSectionToForm(int categoryIndex, int objectIndex,
                                                 int entryIndex) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration) || categoryIndex < 0 ||
        categoryIndex >= static_cast<int>(configuration.categories.size()) ||
        objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object =
        configuration.categories[categoryIndex].objects[objectIndex];
    const v8::metadata::cf::Section* tabular =
        object.section(v8::metadata::cf::SectionKind::TabularSections);
    const v8::metadata::cf::Section* forms =
        object.section(v8::metadata::cf::SectionKind::Forms);
    if (tabular == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(tabular->entries.size())) {
        return false;
    }
    const QString tabularName = toQString(tabular->entries[entryIndex].name);
    QStringList formNames;
    if (forms != nullptr) {
        for (const v8::metadata::cf::Entry& form : forms->entries) {
            formNames.push_back(toQString(form.name));
        }
    }
    if (formNames.isEmpty()) {
        QMessageBox::information(
            this, QStringLiteral("Таблица на форме"),
            QStringLiteral("У внешнего объекта пока нет управляемых форм.\n\n"
                           "Создайте форму (меню объекта → «Создать форму в файле…»), "
                           "а затем повторите «Добавить на форму…»."));
        return false;
    }
    QString formName = formNames.front();
    if (formNames.size() > 1) {
        bool accepted = false;
        formName = QInputDialog::getItem(
            this, QStringLiteral("Табличная часть на форме"),
            QStringLiteral("Форма, на которую добавить таблицу «%1»:").arg(tabularName),
            formNames, 0, false, &accepted);
        if (!accepted || formName.isEmpty()) {
            return false;
        }
    }
    return addExternalFormTableToForm(formName, tabularName);
}

namespace {

/// UUID формы внешнего объекта по её имени в составе.
std::u16string externalFormUuidByName(const v8::metadata::cf::Configuration& configuration,
                                      const QString& formName) {
    const std::u16string wanted = formName.toStdU16String();
    for (const v8::metadata::cf::Category& category : configuration.categories) {
        for (const v8::metadata::cf::Object& object : category.objects) {
            for (const v8::metadata::cf::Section& section : object.sections) {
                if (section.kind != v8::metadata::cf::SectionKind::Forms) {
                    continue;
                }
                for (const v8::metadata::cf::Entry& entry : section.entries) {
                    if (v8::base::equalsIgnoreCase(entry.name, wanted)) {
                        return entry.guid;
                    }
                }
            }
        }
    }
    return {};
}

/// DTO свойств элемента формы: тот же набор полей, что у формы из базы
/// (`updateFormItemInDatabase`), но `catalog` пуст — внешний писатель его
/// игнорирует.
v8::metadata::FormItemUpdate makeExternalFormItemUpdate(const QString& formName,
                                                         const v8::form::Item& item,
                                                         bool eventsChanged) {
    v8::metadata::FormItemUpdate draft;
    draft.form = formName.toStdU16String();
    draft.name = item.name;
    draft.updateTitle = true;
    draft.title = item.title;
    draft.updateTooltip = true;
    draft.tooltip = item.tooltip;
    if (item.type == v8::form::ItemType::Field) {
        draft.updateVisible = true;
        draft.visible = item.visible;
        draft.updateEnabled = true;
        draft.enabled = item.enabled;
        draft.updateReadOnly = true;
        draft.readOnly = item.readOnly;
        draft.updateMultiLine = true;
        draft.multiLine = item.multiLine;
        draft.updateTitleLocation = true;
        draft.titleLocation = static_cast<int>(item.titleLocation);
        draft.updateWidth = true;
        draft.width = item.widthUnits;
        draft.updateHeight = true;
        draft.height = item.heightUnits;
    }
    if (item.type == v8::form::ItemType::Group) {
        draft.updateShowTitle = true;
        draft.showTitle = item.showTitle;
        draft.updateOrientation = true;
        draft.orientation = item.groupMode >= 0 ? item.groupMode
                                                : (item.orientation == 1 ? 1 : 0);
        draft.updateRepresentation = true;
        draft.representation = static_cast<int>(item.representation);
        draft.updateBehavior = true;
        draft.behavior = static_cast<int>(item.behavior);
        draft.updateCollapsed = true;
        draft.collapsed = item.collapsed;
        // Свойства записи обычной группы (вид 5) — как у формы из базы.
        if (item.groupKind == 5) {
            draft.updateVisible = true;
            draft.visible = item.visible;
            draft.updateEnabled = true;
            draft.enabled = item.enabled;
            draft.updateReadOnly = true;
            draft.readOnly = item.readOnly;
            draft.updateWidth = true;
            draft.width = item.widthUnits;
            draft.updateHeight = true;
            draft.height = item.heightUnits;
            draft.updateStretch = true;
            draft.horizontalStretch =
                item.hasHorizontalStretch ? (item.horizontalStretch ? 1 : 0) : 2;
            draft.verticalStretch =
                item.hasVerticalStretch ? (item.verticalStretch ? 1 : 0) : 2;
            draft.updateHorizontalSpacing = true;
            draft.horizontalSpacing = item.horizontalSpacing < 0 ? 0 : item.horizontalSpacing;
            draft.updateVerticalSpacing = true;
            draft.verticalSpacing = item.verticalSpacing < 0 ? 0 : item.verticalSpacing;
            draft.updateHorizontalAlign = true;
            draft.horizontalAlign = item.horizontalAlign >= 0 ? item.horizontalAlign : 3;
            draft.updateVerticalAlign = true;
            draft.verticalAlign =
                item.contentVerticalAlign >= 0 ? item.contentVerticalAlign : 3;
            draft.updateGroupHorizontalAlign = true;
            draft.groupHorizontalAlign =
                item.groupHorizontalAlign >= 0 ? item.groupHorizontalAlign : 3;
            draft.updateGroupVerticalAlign = true;
            draft.groupVerticalAlign =
                item.groupVerticalAlign >= 0 ? item.groupVerticalAlign : 3;
            draft.updateThroughAlign = true;
            draft.throughAlign = item.throughAlign < 0 ? 2 : item.throughAlign;
            draft.updateShowLeftMargin = true;
            draft.showLeftMargin = item.showLeftMargin != 0;
            draft.updateChildItemsWidth = true;
            draft.childItemsWidth = item.childItemsWidth < 0 ? 0 : item.childItemsWidth;
            draft.updateChildrenAlign = true;
            draft.childrenAlign = item.childrenAlign < 0 ? 1 : item.childrenAlign;
            draft.updateToolTipRepresentation = true;
            draft.toolTipRepresentation =
                item.toolTipRepresentation < 0 ? 0 : item.toolTipRepresentation;
            draft.updateBackColor = true;
            draft.backColor = item.backColor;
            draft.updateTitleTextColor = true;
            draft.titleTextColor = item.textColor;
            draft.updateCollapsedTitle = true;
            draft.collapsedTitle = item.collapsedTitle;
        }
    }
    // Обработчики событий элемента: набор заменяется целиком, как у формы из
    // базы; неизменённый набор не переписывается.
    const std::u16string eventTag = v8::form::itemEventTag(item);
    if (eventsChanged && !eventTag.empty() && v8::form::itemEventsMeasured(item)) {
        draft.events.clear = true;
        draft.events.set = item.events;
        draft.createHandlers = true;
    }
    return draft;
}

const v8::form::Item* findButtonReferencingCommand(
    const std::vector<v8::form::Item>& items, const v8::form::Command& command) {
    for (const v8::form::Item& item : items) {
        if (item.type == v8::form::ItemType::Button) {
            const bool byName = item.commandName == u"Form.Command." + command.name;
            const bool byId = command.id >= 0 && item.commandId == command.id &&
                              (item.commandRefGuid.empty() || command.collectionGuid.empty() ||
                               v8::base::equalsIgnoreCase(item.commandRefGuid,
                                                          command.collectionGuid));
            if (byName || byId) {
                return &item;
            }
        }
        if (const v8::form::Item* nested = findButtonReferencingCommand(item.children, command)) {
            return nested;
        }
    }
    return nullptr;
}

} // namespace

FormView* MainWindow::openExternalFormView(const QString& formName) const {
    for (QWidget* widget : contentTabs_) {
        auto* view = dynamic_cast<FormView*>(widget);
        if (view != nullptr && view->isExternalEditing() && view->formName() == formName) {
            return view;
        }
    }
    return nullptr;
}

std::u16string MainWindow::externalFormUuid(const QString& formName) const {
    if (cfReader_ == nullptr) {
        return {};
    }
    return externalFormUuidByName(cfReader_->configuration(), formName);
}

bool MainWindow::readExternalFormForEdit(const QString& formName, v8::form::Form* form,
                                         std::u16string* formUuid, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfReader_ == nullptr || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    const std::u16string uuid = externalFormUuid(formName);
    if (uuid.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Форма «%1» не найдена в файле.").arg(formName);
        }
        return false;
    }
    const std::u16string key = v8::metadata::cf::referencePayloadName(uuid);
    std::vector<std::uint8_t> payload;
    std::u16string failure;
    if (!cfReader_->readElementPayload(key, &payload, &failure)) {
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    if (!v8::form::parseForm(payload, form, &failure)) {
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    if (formUuid != nullptr) {
        *formUuid = uuid;
    }
    return true;
}

bool MainWindow::flushOpenFormModuleBeforeWrite(const QString& formName, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        return true;
    }
    FormView* view = openExternalFormView(formName);
    if (view == nullptr || !view->isModuleModified()) {
        return true;
    }
    // Правка элемента, реквизита или команды перечитывает форму из файла:
    // несохранённый текст модуля писался бы поверх заготовок обработчиков,
    // поэтому сначала сохраняем его, а писатель дописывает процедуры уже к
    // сохранённому тексту.
    const QString text = view->moduleEditorText();
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    const bool written = v8::metadata::cf::writeExternalFormModule(
        path, formName.toStdU16String(), text.toStdU16String(), &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    appendOutput(QStringLiteral("Несохранённый модуль формы «%1» сохранён перед правкой.")
                     .arg(formName));
    return true;
}

bool MainWindow::flushOpenFormModulesBeforeWrite(QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty()) {
        return true;
    }
    std::vector<QString> names;
    for (QWidget* widget : contentTabs_) {
        auto* view = dynamic_cast<FormView*>(widget);
        if (view == nullptr || !view->isExternalEditing() || !view->isModuleModified()) {
            continue;
        }
        const QString name = view->formName();
        if (std::find(names.begin(), names.end(), name) == names.end()) {
            names.push_back(name);
        }
    }
    for (const QString& name : names) {
        if (!flushOpenFormModuleBeforeWrite(name, error)) {
            return false;
        }
    }
    return true;
}

void MainWindow::refreshOpenExternalFormViews() {
    if (cfReader_ == nullptr) {
        return;
    }
    struct ViewRef {
        QString uuid;
        QString name;
    };
    std::vector<ViewRef> views;
    for (auto it = contentTabs_.constBegin(); it != contentTabs_.constEnd(); ++it) {
        auto* view = dynamic_cast<FormView*>(it.value());
        if (view == nullptr || !view->isExternalEditing()) {
            continue;
        }
        QString uuid = it.key();
        if (uuid.endsWith(QStringLiteral(".0"))) {
            uuid.chop(2);
        }
        views.push_back(ViewRef{uuid, view->formName()});
    }
    for (const ViewRef& view : views) {
        refreshOpenFormView(view.uuid.toStdU16String(), view.name, QString());
    }
}

bool MainWindow::updateFormItemInExternal(const QString& formName, const v8::form::Item& item,
                                          bool eventsChanged, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    if (item.name.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("У элемента нет имени — сохранять нечего.");
        }
        return false;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    const v8::metadata::FormItemUpdate draft =
        makeExternalFormItemUpdate(formName, item, eventsChanged);
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::FormWriteResult result;
    const bool written =
        v8::metadata::cf::updateExternalFormItem(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    refreshOpenFormView(result.uuid, formName, toQString(item.name));
    appendOutput(QStringLiteral("Свойства элемента «%1» сохранены в форму «%2» внешнего объекта")
                     .arg(toQString(item.name), formName));
    return true;
}

bool MainWindow::updateFormSettingsInExternal(const QString& formName, const v8::form::Form& form,
                                              bool headerChanged, bool eventsChanged,
                                              QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    if (!headerChanged && !eventsChanged) {
        return true;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    std::u16string failure;
    std::u16string formUuid = externalFormUuid(formName);
    std::vector<std::u16string> handlersCreated;
    if (headerChanged) {
        v8::metadata::FormHeaderUpdate header;
        header.form = formName.toStdU16String();
        header.updateTitle = true;
        header.title = form.title;
        header.updateAutoTitle = true;
        header.autoTitle = form.autoTitle;
        header.updateCommandBarLocation = true;
        header.commandBarLocation = form.commandBarLocation;
        header.updateVerticalScroll = true;
        header.verticalScroll = v8::form::scrollPolicyCode(form.verticalScroll);
        cfReader_.reset();
        v8::metadata::FormWriteResult result;
        const bool written =
            v8::metadata::cf::updateExternalFormHeader(path, header, &result, &failure);
        reloadConfigurationSilently();
        if (!written) {
            appendOutput(toQString(failure));
            if (error != nullptr) {
                *error = toQString(failure);
            }
            return false;
        }
        if (!result.uuid.empty()) {
            formUuid = result.uuid;
        }
    }
    if (eventsChanged) {
        v8::metadata::FormEventsUpdate events;
        events.form = formName.toStdU16String();
        events.events.clear = true;
        events.events.set = form.events;
        events.createHandlers = true;
        cfReader_.reset();
        v8::metadata::FormWriteResult result;
        const bool written =
            v8::metadata::cf::updateExternalFormEvents(path, events, &result, &failure);
        reloadConfigurationSilently();
        if (!written) {
            appendOutput(toQString(failure));
            if (error != nullptr) {
                *error = toQString(failure);
            }
            return false;
        }
        if (!result.uuid.empty()) {
            formUuid = result.uuid;
        }
        handlersCreated = result.handlersCreated;
    }
    refreshOpenFormView(formUuid, formName, QString());
    if (headerChanged) {
        appendOutput(QStringLiteral("Заголовок формы «%1» сохранён во внешнем объекте")
                         .arg(formName));
    }
    if (eventsChanged) {
        appendOutput(QStringLiteral("События формы «%1» сохранены во внешнем объекте")
                         .arg(formName));
    }
    if (!handlersCreated.empty()) {
        appendOutput(QStringLiteral("Заготовки процедур: %1")
                         .arg(static_cast<int>(handlersCreated.size())));
    }
    return true;
}

bool MainWindow::writeGroupToFormInExternal(const QString& formName, const QString& name,
                                            const QString& title, int orientation, int behavior,
                                            int representation, int showTitle, int collapsed,
                                            QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    if (name.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите имя группы.");
        }
        return false;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    v8::metadata::FormGroupDraft draft;
    draft.form = formName.toStdU16String();
    draft.name = name.trimmed().toStdU16String();
    draft.title = title.toStdU16String();
    draft.orientation = orientation;
    draft.behavior = behavior;
    draft.representation = representation;
    draft.showTitle = showTitle;
    draft.collapsed = collapsed;
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::FormWriteResult result;
    const bool written = v8::metadata::cf::addExternalFormGroup(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    refreshOpenFormView(result.uuid, formName, name.trimmed());
    appendOutput(QStringLiteral("В форму «%1» добавлена группа «%2»")
                     .arg(formName, name.trimmed()));
    return true;
}

void MainWindow::addGroupToFormInExternal(const QString& formName) {
    if (cfPath_.isEmpty()) {
        return;
    }
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Добавить группу"), QStringLiteral("Имя группы:"),
        QLineEdit::Normal, QStringLiteral("Группа1"), &ok);
    if (!ok || name.trimmed().isEmpty()) {
        return;
    }
    const QString title = QInputDialog::getText(
        this, QStringLiteral("Добавить группу"), QStringLiteral("Заголовок:"),
        QLineEdit::Normal, name.trimmed(), &ok);
    if (!ok) {
        return;
    }
    const QString orientations[4] = {
        QStringLiteral("Вертикальная"), QStringLiteral("Горизонтальная"),
        QStringLiteral("Всегда горизонтальная"),
        QStringLiteral("Горизонтальная при возможности")};
    const QString orientationLabel = QInputDialog::getItem(
        this, QStringLiteral("Добавить группу"), QStringLiteral("Ориентация:"),
        {orientations[0], orientations[1], orientations[2], orientations[3]}, 0,
        false, &ok);
    if (!ok) {
        return;
    }
    const int orientation =
        orientationLabel == orientations[3]
            ? 3
            : (orientationLabel == orientations[2]
                   ? 2
                   : (orientationLabel == orientations[1] ? 1 : 0));
    QString writeError;
    if (!writeGroupToFormInExternal(formName, name, title, orientation, -1, -1, -1, -1,
                                    &writeError)) {
        QMessageBox::warning(this, QStringLiteral("Добавить группу"), writeError);
    }
}

bool MainWindow::writeButtonToFormInExternal(const QString& formName, const QString& name,
                                             const QString& title, const QString& command,
                                             const QString& action, const QString& container,
                                             QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    if (name.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите имя кнопки.");
        }
        return false;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    v8::metadata::FormButtonDraft draft;
    draft.form = formName.toStdU16String();
    draft.name = name.trimmed().toStdU16String();
    draft.title = title.trimmed().toStdU16String();
    draft.command = command.trimmed().toStdU16String();
    draft.action = action.trimmed().toStdU16String();
    draft.group = container.trimmed().toStdU16String();
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::FormWriteResult result;
    const bool written = v8::metadata::cf::addExternalFormButton(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    refreshOpenFormView(result.uuid, formName, toQString(draft.name));
    appendOutput(QStringLiteral("В форму «%1» добавлена кнопка «%2»")
                     .arg(formName, toQString(draft.name)));
    return true;
}

bool MainWindow::writeDecorationToFormInExternal(const QString& formName, const QString& name,
                                                 const QString& title, const QString& container,
                                                 QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    if (name.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите имя надписи.");
        }
        return false;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    v8::metadata::FormDecorationDraft draft;
    draft.form = formName.toStdU16String();
    draft.name = name.trimmed().toStdU16String();
    draft.title = title.trimmed().toStdU16String();
    draft.group = container.trimmed().toStdU16String();
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::FormWriteResult result;
    const bool written =
        v8::metadata::cf::addExternalFormDecoration(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    refreshOpenFormView(result.uuid, formName, toQString(draft.name));
    appendOutput(QStringLiteral("В форму «%1» добавлена надпись «%2»")
                     .arg(formName, toQString(draft.name)));
    return true;
}

bool MainWindow::writePagesToFormInExternal(const QString& formName, const QString& name,
                                            const QString& title, const QString& container,
                                            QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    if (name.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите имя группы страниц.");
        }
        return false;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    v8::metadata::FormPagesDraft draft;
    draft.form = formName.toStdU16String();
    draft.name = name.trimmed().toStdU16String();
    draft.title = title.trimmed().toStdU16String();
    draft.group = container.trimmed().toStdU16String();
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::FormWriteResult result;
    const bool written = v8::metadata::cf::addExternalFormPages(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    refreshOpenFormView(result.uuid, formName, toQString(draft.name));
    appendOutput(QStringLiteral("В форму «%1» добавлены страницы «%2»")
                     .arg(formName, toQString(draft.name)));
    return true;
}

bool MainWindow::writePageToFormInExternal(const QString& formName, const QString& pages,
                                           const QString& name, const QString& title,
                                           QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    if (name.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите имя страницы.");
        }
        return false;
    }
    if (pages.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Не указана группа страниц.");
        }
        return false;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    v8::metadata::FormPageDraft draft;
    draft.form = formName.toStdU16String();
    draft.pages = pages.trimmed().toStdU16String();
    draft.name = name.trimmed().toStdU16String();
    draft.title = title.trimmed().toStdU16String();
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::FormWriteResult result;
    const bool written = v8::metadata::cf::addExternalFormPage(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    refreshOpenFormView(result.uuid, formName, toQString(draft.name));
    appendOutput(QStringLiteral("В форму «%1» добавлена страница «%2»")
                     .arg(formName, toQString(draft.name)));
    return true;
}

bool MainWindow::removeFormItemFromExternal(const QString& formName, const QString& itemName,
                                            QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    if (itemName.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("У элемента нет имени — удалять нечего.");
        }
        return false;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    v8::metadata::FormItemDelete draft;
    draft.form = formName.toStdU16String();
    draft.name = itemName.trimmed().toStdU16String();
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::FormWriteResult result;
    const bool written = v8::metadata::cf::removeExternalFormItem(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    refreshOpenFormView(result.uuid, formName, QString());
    appendOutput(QStringLiteral("Из формы «%1» удалён элемент «%2»")
                     .arg(formName, itemName.trimmed()));
    return true;
}

bool MainWindow::moveFormItemFromExternal(const QString& formName, const QString& itemName,
                                          int offset, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    if (offset == 0 || itemName.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Нечего переставлять.");
        }
        return false;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    v8::metadata::FormItemMove draft;
    draft.form = formName.toStdU16String();
    draft.name = itemName.trimmed().toStdU16String();
    draft.offset = offset < 0 ? -1 : 1;
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::FormWriteResult result;
    const bool written = v8::metadata::cf::moveExternalFormItem(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    refreshOpenFormView(result.uuid, formName, toQString(draft.name));
    appendOutput(QStringLiteral("Элемент «%1» формы «%2» перемещён %3")
                     .arg(itemName.trimmed(), formName,
                          offset < 0 ? QStringLiteral("выше") : QStringLiteral("ниже")));
    return true;
}

bool MainWindow::writeFieldToGroupInExternal(const QString& formName, const QString& field,
                                             const QString& group, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    if (field.trimmed().isEmpty() || group.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите поле и группу или страницу.");
        }
        return false;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    v8::metadata::FormFieldGroupMove draft;
    draft.form = formName.toStdU16String();
    draft.field = field.trimmed().toStdU16String();
    draft.group = group.trimmed().toStdU16String();
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::FormWriteResult result;
    const bool written =
        v8::metadata::cf::moveExternalFormFieldToGroup(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    refreshOpenFormView(result.uuid, formName, toQString(draft.field));
    appendOutput(QStringLiteral("Поле «%1» помещено в «%2»")
                     .arg(toQString(draft.field), toQString(draft.group)));
    return true;
}

bool MainWindow::writeFieldOutOfGroupInExternal(const QString& formName, const QString& field,
                                                const QString& group, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    if (field.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите поле.");
        }
        return false;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    v8::metadata::FormFieldGroupOut draft;
    draft.form = formName.toStdU16String();
    draft.field = field.trimmed().toStdU16String();
    draft.group = group.trimmed().toStdU16String();
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::FormWriteResult result;
    const bool written =
        v8::metadata::cf::moveExternalFormFieldOutOfGroup(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    refreshOpenFormView(result.uuid, formName, toQString(draft.field));
    if (draft.group.empty()) {
        appendOutput(QStringLiteral("Поле «%1» возвращено на верхний уровень формы")
                         .arg(toQString(draft.field)));
    } else {
        appendOutput(QStringLiteral("Поле «%1» возвращено из «%2» на верхний уровень формы")
                         .arg(toQString(draft.field), toQString(draft.group)));
    }
    return true;
}

bool MainWindow::writeFieldOrderInExternal(const QString& formName, const QString& group,
                                           const QString& field, bool up, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    if (group.trimmed().isEmpty() || field.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите группу или страницу и поле.");
        }
        return false;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    v8::metadata::FormFieldGroupReorder draft;
    draft.form = formName.toStdU16String();
    draft.group = group.trimmed().toStdU16String();
    draft.field = field.trimmed().toStdU16String();
    draft.offset = up ? -1 : 1;
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::FormWriteResult result;
    const bool written =
        v8::metadata::cf::moveExternalFormFieldInGroup(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    refreshOpenFormView(result.uuid, formName, toQString(draft.field));
    appendOutput(QStringLiteral("Поле «%1» перемещено %2 в «%3»")
                     .arg(toQString(draft.field),
                          up ? QStringLiteral("выше") : QStringLiteral("ниже"),
                          toQString(draft.group)));
    return true;
}

bool MainWindow::writeFieldToFormInExternal(const QString& formName, const QString& fieldName,
                                            const QString& attribute, const QString& title,
                                            const QString& groupName, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    if (fieldName.trimmed().isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Укажите имя поля.");
        }
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    QString wanted = attribute.trimmed();
    // Тот же путь, что у поля из формы из базы: пользователь может написать
    // имя реквизита или `Объект.Реквизит` / `ТЧ.Колонка`.
    if (wanted.startsWith(QStringLiteral("Объект."), Qt::CaseInsensitive)) {
        wanted = wanted.mid(7);
    }
    v8::metadata::cf::ExternalFormFieldDraft draft;
    draft.form = formName.toStdU16String();
    draft.name = fieldName.trimmed().toStdU16String();
    draft.title = title.trimmed().toStdU16String();
    bool resolved = false;
    v8::metadata::cf::ExternalObjectInfo objectInfo;
    std::u16string readFailure;
    const bool haveObjectInfo = v8::metadata::cf::readExternalObject(path, &objectInfo, &readFailure);
    if (wanted.contains(QLatin1Char('.'))) {
        const QString sectionName = wanted.section(QLatin1Char('.'), 0, -2);
        const QString columnName = wanted.section(QLatin1Char('.'), -1);
        if (haveObjectInfo) {
            for (const v8::metadata::cf::ExternalTabularSectionInfo& section :
                 objectInfo.tabularSections) {
                if (!v8::base::equalsIgnoreCase(section.name, sectionName.toStdU16String())) {
                    continue;
                }
                for (const v8::metadata::cf::ExternalAttributeInfo& column : section.attributes) {
                    if (v8::base::equalsIgnoreCase(column.name, columnName.toStdU16String())) {
                        draft.source = v8::metadata::cf::ExternalFormFieldSource::TabularColumn;
                        draft.tabular = section.name;
                        draft.attribute = column.name;
                        resolved = true;
                    }
                }
            }
        }
    }
    if (!resolved && haveObjectInfo) {
        for (const v8::metadata::cf::ExternalAttributeInfo& attributeInfo :
             objectInfo.attributes) {
            if (wanted.isEmpty() ||
                v8::base::equalsIgnoreCase(attributeInfo.name, wanted.toStdU16String())) {
                draft.source = v8::metadata::cf::ExternalFormFieldSource::ObjectAttribute;
                draft.attribute = attributeInfo.name;
                resolved = true;
                break;
            }
        }
    }
    if (!resolved) {
        std::vector<v8::metadata::cf::ExternalFormAttributeInfo> formAttributes;
        std::u16string formFailure;
        if (v8::metadata::cf::readExternalFormAttributes(path, formName.toStdU16String(),
                                                         &formAttributes, &formFailure)) {
            for (const v8::metadata::cf::ExternalFormAttributeInfo& attributeInfo :
                 formAttributes) {
                if (wanted.isEmpty() ||
                    v8::base::equalsIgnoreCase(attributeInfo.name, wanted.toStdU16String())) {
                    draft.source = v8::metadata::cf::ExternalFormFieldSource::FormAttribute;
                    draft.attribute = attributeInfo.name;
                    resolved = true;
                    break;
                }
            }
        }
    }
    if (!resolved) {
        if (error != nullptr) {
            *error = wanted.isEmpty()
                         ? QStringLiteral("У внешнего объекта нет реквизитов, которые можно "
                                          "вывести полем.")
                         : QStringLiteral("Реквизит «%1» не найден у внешнего объекта или его "
                                          "формы.")
                               .arg(wanted);
        }
        return false;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::cf::ExternalFormFieldInfo result;
    const bool written =
        v8::metadata::cf::addExternalFormField(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    QString selectName = toQString(result.name);
    if (!groupName.trimmed().isEmpty()) {
        v8::metadata::FormFieldGroupMove move;
        move.form = formName.toStdU16String();
        move.field = result.name;
        move.group = groupName.trimmed().toStdU16String();
        cfReader_.reset();
        failure.clear();
        v8::metadata::FormWriteResult moveResult;
        const bool moved =
            v8::metadata::cf::moveExternalFormFieldToGroup(path, move, &moveResult, &failure);
        reloadConfigurationSilently();
        if (!moved) {
            appendOutput(toQString(failure));
            if (error != nullptr) {
                *error = toQString(failure);
            }
            // Поле уже записано в форму — перечитываем вкладку, чтобы она не
            // расходилась с файлом.
            refreshOpenFormView(result.formUuid, formName, toQString(result.name));
            return false;
        }
    }
    refreshOpenFormView(result.formUuid, formName, selectName);
    appendOutput(QStringLiteral("В форму «%1» добавлено поле «%2»")
                     .arg(formName, toQString(result.name)));
    if (!groupName.trimmed().isEmpty()) {
        appendOutput(QStringLiteral("Поле «%1» помещено в «%2»")
                         .arg(toQString(result.name), groupName.trimmed()));
    }
    return true;
}

bool MainWindow::editExternalFormAttribute(const QString& formName, const QString& attributeName,
                                           bool interactive) {
    if (cfReader_ == nullptr || formName.isEmpty() || attributeName.isEmpty()) {
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    std::u16string failure;
    std::vector<v8::metadata::cf::ExternalFormAttributeInfo> attributes;
    if (!v8::metadata::cf::readExternalFormAttributes(
            path, formName.toStdU16String(), &attributes, &failure)) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит формы"), toQString(failure));
        }
        return false;
    }
    const auto found = std::find_if(
        attributes.begin(), attributes.end(),
        [&attributeName](const v8::metadata::cf::ExternalFormAttributeInfo& attribute) {
            return v8::base::equalsIgnoreCase(attribute.name,
                                              attributeName.toStdU16String());
        });
    if (found == attributes.end()) {
        const QString message =
            QStringLiteral("Реквизит формы «%1» не найден.").arg(attributeName);
        appendOutput(message);
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит формы"), message);
        }
        return false;
    }
    const v8::metadata::cf::ExternalFormAttributeInfo existing = *found;
    const bool unknownType =
        existing.kind == v8::metadata::cf::ExternalValueKind::Unknown;
    const v8::metadata::AttributeKind existingKind =
        attributeKindFromExternal(existing.kind);

    CatalogAttributeDialog dialog(this);
    dialog.setExisting(toQString(existing.name), existingKind,
                       static_cast<int>(existing.length), static_cast<int>(existing.digits),
                       static_cast<int>(existing.fraction), toQString(existing.synonym),
                       QString());
    dialog.setExternalFormAttributeMode(formName);
    dialog.setAddFieldOptionVisible(false);
    if (unknownType) {
        dialog.setUnknownType(toQString(existing.typeText), toQString(existing.typePattern));
    } else {
        if (!existing.referenceTypes.empty()) {
            dialog.setExternalReferenceGuids(referenceGuidStrings(existing.referenceTypes));
        }
        if (existing.hasUnknownBranches ||
            (existing.kind != v8::metadata::cf::ExternalValueKind::Reference &&
             !existing.referenceTypes.empty())) {
            dialog.setExternalFormTypeWarning(
                QStringLiteral("В шаблоне типа есть составные или неучтённые ветви. "
                               "При смене типа они сохраняются."));
        }
    }
    dialog.setWindowTitle(QStringLiteral("Свойства реквизита формы"));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    std::optional<v8::metadata::cf::ExternalValueKind> selectedKind;
    if (!unknownType) {
        selectedKind = externalValueKind(dialog.kind());
        if (!selectedKind.has_value()) {
            QMessageBox::warning(this, QStringLiteral("Реквизит формы"),
                                 QStringLiteral("Этот тип реквизита не поддерживается."));
            return false;
        }
    }

    v8::metadata::cf::ExternalFormAttributeUpdate update;
    update.form = formName.toStdU16String();
    update.name = existing.name;
    if (dialog.name().toStdU16String() != existing.name) {
        update.newName = dialog.name().toStdU16String();
    }
    if (dialog.synonym().toStdU16String() != existing.synonym) {
        update.synonym = dialog.synonym().toStdU16String();
    }
    if (!unknownType) {
        if (dialog.kind() != existingKind ||
            static_cast<std::uint32_t>(dialog.length()) != existing.length ||
            static_cast<std::uint32_t>(dialog.digits()) != existing.digits ||
            static_cast<std::uint32_t>(dialog.fraction()) != existing.fraction) {
            update.kind = *selectedKind;
            update.length = static_cast<std::uint32_t>(dialog.length());
            update.digits = static_cast<std::uint32_t>(dialog.digits());
            update.fraction = static_cast<std::uint32_t>(dialog.fraction());
        }
        const std::vector<std::u16string> selectedReferenceTypes =
            attributeReferenceTypes(dialog.referenceGuids());
        const bool keepMixedReferences =
            existing.kind == v8::metadata::cf::ExternalValueKind::Reference &&
            *selectedKind != v8::metadata::cf::ExternalValueKind::Reference &&
            !selectedReferenceTypes.empty();
        if (keepMixedReferences ||
            !sameReferenceTypes(existing.referenceTypes, selectedReferenceTypes)) {
            update.referenceTypes = selectedReferenceTypes;
        }
    }
    if (!update.newName.has_value() && !update.synonym.has_value() &&
        !update.kind.has_value() && !update.referenceTypes.has_value()) {
        statusBar()->showMessage(QStringLiteral("Реквизит формы не изменён"), 5000);
        return false;
    }
    QString moduleError;
    if (!flushOpenFormModuleBeforeWrite(formName, &moduleError)) {
        appendOutput(moduleError);
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит формы не записан"), moduleError);
        }
        return false;
    }
    cfReader_.reset();
    failure.clear();
    v8::metadata::cf::ExternalFormAttributeInfo result;
    const bool written = v8::metadata::cf::updateExternalFormAttribute(path, update, &result,
                                                                      &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит формы не записан"),
                                 toQString(failure));
        }
        return false;
    }
    const std::u16string formUuid = result.formUuid.empty() ? existing.formUuid : result.formUuid;
    refreshOpenFormView(formUuid, formName, QString());
    if (FormView* view = openExternalFormView(formName)) {
        view->showAttributesTab();
    }
    appendOutput(QStringLiteral("Реквизит формы изменён: %1 — %2")
                     .arg(toQString(result.name), toQString(result.typeText)));
    statusBar()->showMessage(QStringLiteral("Реквизит формы записан в файл"));
    return true;
}

bool MainWindow::removeExternalFormAttribute(const QString& formName, const QString& attributeName,
                                             bool interactive, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfReader_ == nullptr || formName.isEmpty() || attributeName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    if (interactive &&
        QMessageBox::question(
            this, QStringLiteral("Удалить реквизит формы"),
            QStringLiteral("Удалить реквизит формы «%1» из формы «%2»?\n\n"
                           "Если он используется в элементах формы, ссылки будут очищены "
                           "только после отдельного подтверждения.")
                .arg(attributeName, formName)) != QMessageBox::Yes) {
        return false;
    }
    const std::u16string formUuid = externalFormUuid(formName);
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    std::vector<v8::metadata::cf::ExternalReferenceInfo> references;
    v8::metadata::cf::ExternalRemoveOptions options;
    options.references = &references;
    cfReader_.reset();
    std::u16string failure;
    bool removed = v8::metadata::cf::removeExternalFormAttribute(
        path, formName.toStdU16String(), attributeName.toStdU16String(), options, &failure);
    reloadConfigurationSilently();
    bool cleared = false;
    if (!removed && interactive && !references.empty()) {
        if (QMessageBox::question(
                this, QStringLiteral("Очистить ссылки"),
                toQString(failure) +
                    QStringLiteral("\n\nОчистить ссылки в форме и удалить?")) !=
            QMessageBox::Yes) {
            return false;
        }
        references.clear();
        options.clearReferences = true;
        failure.clear();
        cfReader_.reset();
        removed = v8::metadata::cf::removeExternalFormAttribute(
            path, formName.toStdU16String(), attributeName.toStdU16String(), options, &failure);
        reloadConfigurationSilently();
        cleared = removed && !references.empty();
    }
    if (!removed) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    if (!formUuid.empty()) {
        refreshOpenFormView(formUuid, formName, QString());
    }
    if (FormView* view = openExternalFormView(formName)) {
        view->showAttributesTab();
    }
    appendOutput(QStringLiteral("Реквизит формы удалён: %1%2")
                     .arg(attributeName,
                          cleared ? QStringLiteral(" (ссылки очищены)") : QString()));
    statusBar()->showMessage(QStringLiteral("Реквизит формы удалён из файла"));
    return true;
}

bool MainWindow::setExternalFormAttributeUseAlways(const QString& formName,
                                                   const QString& attributeName,
                                                   const QString& columnName,
                                                   bool useAlways, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfReader_ == nullptr || formName.isEmpty() || attributeName.isEmpty() ||
        columnName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    const std::u16string formUuid = externalFormUuid(formName);
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    const bool written = v8::metadata::cf::setExternalFormAttributeUseAlways(
        path, formName.toStdU16String(), attributeName.toStdU16String(),
        columnName.toStdU16String(), useAlways, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    if (!formUuid.empty()) {
        refreshOpenFormView(formUuid, formName, QString());
    }
    if (FormView* view = openExternalFormView(formName)) {
        view->showAttributesTab();
    }
    appendOutput(QStringLiteral("«Использовать всегда» %1: %2 — %3")
                     .arg(useAlways ? QStringLiteral("включено") : QStringLiteral("выключено"),
                          attributeName, columnName));
    statusBar()->showMessage(QStringLiteral("Реквизит формы сохранён в файл"));
    return true;
}

bool MainWindow::addExternalFormCommand(const QString& formName) {
    if (cfReader_ == nullptr || formName.isEmpty()) {
        return false;
    }
    if (!isExternalConfiguration(cfReader_->configuration())) {
        return false;
    }
    FormCommandDialog dialog(FormCommandDialog::Mode::Create, this);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    const QString name = dialog.commandName();
    v8::metadata::cf::ExternalFormCommandDraft draft;
    draft.form = formName.toStdU16String();
    draft.name = name.toStdU16String();
    draft.synonym = dialog.commandSynonym().toStdU16String();
    draft.action = dialog.commandAction().toStdU16String();
    QString moduleError;
    if (!flushOpenFormModuleBeforeWrite(formName, &moduleError)) {
        appendOutput(moduleError);
        QMessageBox::warning(this, QStringLiteral("Команда не добавлена"), moduleError);
        return false;
    }
    const std::u16string formUuid = externalFormUuid(formName);
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    const bool written =
        v8::metadata::cf::addExternalFormCommand(path, draft, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        QMessageBox::warning(this, QStringLiteral("Команда не добавлена"),
                             toQString(failure));
        return false;
    }
    if (!formUuid.empty()) {
        refreshOpenFormView(formUuid, formName, QString());
    }
    if (FormView* view = openExternalFormView(formName)) {
        view->showCommandsTab();
    }
    appendOutput(QStringLiteral("Команда «%1» добавлена в форму «%2»").arg(name, formName));
    statusBar()->showMessage(QStringLiteral("Команда формы записана в файл"));
    return true;
}

bool MainWindow::editExternalFormCommand(const QString& formName, const QString& commandName,
                                         bool interactive) {
    v8::form::Form form;
    std::u16string formUuid;
    QString readError;
    if (!readExternalFormForEdit(formName, &form, &formUuid, &readError)) {
        appendOutput(readError);
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Команда формы"), readError);
        }
        return false;
    }
    const v8::form::Command* command = nullptr;
    for (const v8::form::Command& candidate : form.commands) {
        if (v8::base::equalsIgnoreCase(candidate.name, commandName.toStdU16String())) {
            command = &candidate;
            break;
        }
    }
    if (command == nullptr) {
        const QString message =
            QStringLiteral("Команда «%1» не найдена в форме «%2».").arg(commandName, formName);
        appendOutput(message);
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Команда формы"), message);
        }
        return false;
    }
    FormCommandDialog dialog(toQString(command->name), toQString(command->synonym),
                             toQString(command->action), this);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    const QString newName = dialog.commandName();
    const QString newSynonym = dialog.commandSynonym();
    const QString newAction = dialog.commandAction();
    if (newName == toQString(command->name) &&
        newSynonym == toQString(command->synonym) &&
        newAction == toQString(command->action)) {
        statusBar()->showMessage(QStringLiteral("Команда не изменена"), 5000);
        return false;
    }
    QString writeError;
    if (!applyExternalFormCommandUpdate(formName, toQString(command->name), newName, newSynonym,
                                        newAction, &writeError)) {
        if (!writeError.isEmpty()) {
            appendOutput(writeError);
            if (interactive) {
                QMessageBox::warning(this, QStringLiteral("Команда не записана"), writeError);
            }
        }
        return false;
    }
    return true;
}

bool MainWindow::writeExternalFormCommandUpdate(
    const QString& formName, const QString& commandName,
    const std::optional<std::u16string>& newName, const std::optional<std::u16string>& synonym,
    const std::optional<std::u16string>& action, std::u16string formUuid, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (!newName.has_value() && !synonym.has_value() && !action.has_value()) {
        return true;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    v8::metadata::cf::ExternalFormCommandUpdate update;
    update.form = formName.toStdU16String();
    update.name = commandName.toStdU16String();
    update.newName = newName;
    update.synonym = synonym;
    update.action = action;
    update.createHandlers = true;
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    const bool written = v8::metadata::cf::updateExternalFormCommand(path, update, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    if (!formUuid.empty()) {
        refreshOpenFormView(formUuid, formName, QString());
    }
    const std::u16string finalName = newName.has_value() ? *newName : update.name;
    appendOutput(QStringLiteral("Команда «%1» формы «%2» изменена")
                     .arg(toQString(finalName), formName));
    statusBar()->showMessage(QStringLiteral("Команда формы сохранена в файл"));
    return true;
}

bool MainWindow::applyExternalFormCommandUpdate(const QString& formName,
                                                const QString& commandName,
                                                const QString& newName, const QString& synonym,
                                                const QString& action, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    v8::form::Form form;
    std::u16string formUuid;
    QString readError;
    if (!readExternalFormForEdit(formName, &form, &formUuid, &readError)) {
        if (error != nullptr) {
            *error = readError;
        }
        return false;
    }
    const v8::form::Command* command = nullptr;
    for (const v8::form::Command& candidate : form.commands) {
        if (v8::base::equalsIgnoreCase(candidate.name, commandName.toStdU16String())) {
            command = &candidate;
            break;
        }
    }
    if (command == nullptr) {
        if (error != nullptr) {
            *error = QStringLiteral("Команда «%1» не найдена в форме «%2».")
                         .arg(commandName, formName);
        }
        return false;
    }
    std::optional<std::u16string> nameUpdate;
    if (!newName.trimmed().isEmpty() &&
        newName.trimmed() != toQString(command->name)) {
        nameUpdate = newName.trimmed().toStdU16String();
    }
    std::optional<std::u16string> synonymUpdate;
    if (synonym.trimmed() != toQString(command->synonym)) {
        synonymUpdate = synonym.trimmed().toStdU16String();
    }
    std::optional<std::u16string> actionUpdate;
    if (!action.trimmed().isEmpty() &&
        action.trimmed() != toQString(command->action)) {
        actionUpdate = action.trimmed().toStdU16String();
    }
    if (!nameUpdate.has_value() && !synonymUpdate.has_value() && !actionUpdate.has_value()) {
        statusBar()->showMessage(QStringLiteral("Команда не изменена"), 5000);
        return true;
    }
    return writeExternalFormCommandUpdate(formName, commandName, nameUpdate, synonymUpdate,
                                          actionUpdate, formUuid, error);
}

bool MainWindow::setExternalFormCommand(const QString& formName, const QString& commandName,
                                        const QString& newName, const QString& synonym,
                                        const QString& action) {
    v8::form::Form form;
    std::u16string formUuid;
    QString readError;
    if (!readExternalFormForEdit(formName, &form, &formUuid, &readError)) {
        appendOutput(readError);
        return false;
    }
    const v8::form::Command* command = nullptr;
    for (const v8::form::Command& candidate : form.commands) {
        if (v8::base::equalsIgnoreCase(candidate.name, commandName.toStdU16String())) {
            command = &candidate;
            break;
        }
    }
    if (command == nullptr) {
        appendOutput(QStringLiteral("Команда «%1» не найдена в форме «%2».")
                         .arg(commandName, formName));
        return false;
    }
    // Пустые аргументы smoke-пути оставляют соответствующее поле команды как
    // есть; диалог `editExternalFormCommand` умеет и очистить синоним.
    const QString targetName =
        newName.trimmed().isEmpty() ? toQString(command->name) : newName.trimmed();
    const QString targetSynonym =
        synonym.trimmed().isEmpty() ? toQString(command->synonym) : synonym.trimmed();
    const QString targetAction =
        action.trimmed().isEmpty() ? toQString(command->action) : action.trimmed();
    QString error;
    if (!applyExternalFormCommandUpdate(formName, commandName, targetName, targetSynonym,
                                        targetAction, &error)) {
        appendOutput(error);
        qWarning("v8designer: команда «%s» формы «%s» не изменена: %s",
                 qUtf8Printable(commandName), qUtf8Printable(formName),
                 qUtf8Printable(error));
        return false;
    }
    return true;
}

bool MainWindow::removeExternalFormCommand(const QString& formName, const QString& commandName,
                                           bool interactive, QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfReader_ == nullptr || formName.isEmpty() || commandName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    v8::form::Form form;
    std::u16string formUuid;
    QString readError;
    if (!readExternalFormForEdit(formName, &form, &formUuid, &readError)) {
        if (error != nullptr) {
            *error = readError;
        }
        return false;
    }
    const v8::form::Command* command = nullptr;
    for (const v8::form::Command& candidate : form.commands) {
        if (v8::base::equalsIgnoreCase(candidate.name, commandName.toStdU16String())) {
            command = &candidate;
            break;
        }
    }
    if (command == nullptr) {
        if (error != nullptr) {
            *error = QStringLiteral("Команда «%1» не найдена в форме «%2».")
                         .arg(commandName, formName);
        }
        return false;
    }
    if (const v8::form::Item* button = findButtonReferencingCommand(form.items, *command)) {
        const QString message =
            QStringLiteral("Команда «%1» используется кнопкой «%2»: сначала удалите или "
                           "переназначьте кнопку.")
                .arg(commandName, toQString(button->name));
        if (error != nullptr) {
            *error = message;
        }
        appendOutput(message);
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Удалить команду"), message);
        }
        return false;
    }
    if (interactive &&
        QMessageBox::question(
            this, QStringLiteral("Удалить команду"),
            QStringLiteral("Удалить команду «%1» из формы «%2»?\n\n"
                           "Процедура-обработчик в модуле формы останется.")
                .arg(commandName, formName)) != QMessageBox::Yes) {
        return false;
    }
    if (!flushOpenFormModuleBeforeWrite(formName, error)) {
        return false;
    }
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    const bool removed = v8::metadata::cf::removeExternalFormCommand(
        path, formName.toStdU16String(), command->name, &failure);
    reloadConfigurationSilently();
    if (!removed) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    if (!formUuid.empty()) {
        refreshOpenFormView(formUuid, formName, QString());
    }
    appendOutput(QStringLiteral("Команда «%1» удалена из формы «%2»")
                     .arg(commandName, formName));
    statusBar()->showMessage(QStringLiteral("Команда удалена из файла"));
    return true;
}

bool MainWindow::saveExternalFormModule(const QString& formName, const QString& text,
                                        QString* error) {
    if (error != nullptr) {
        error->clear();
    }
    if (cfPath_.isEmpty() || formName.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Файл внешнего объекта не открыт.");
        }
        return false;
    }
    FormView* view = openExternalFormView(formName);
    const QString selectedName = view != nullptr ? view->selectedItemName() : QString();
    const std::u16string formUuid = externalFormUuid(formName);
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    const bool written = v8::metadata::cf::writeExternalFormModule(
        path, formName.toStdU16String(), text.toStdU16String(), &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        if (error != nullptr) {
            *error = toQString(failure);
        }
        return false;
    }
    if (!formUuid.empty()) {
        refreshOpenFormView(formUuid, formName, selectedName);
    }
    appendOutput(QStringLiteral("Модуль формы «%1» сохранён в файл").arg(formName));
    statusBar()->showMessage(QStringLiteral("Модуль формы сохранён в файл"));
    return true;
}

bool MainWindow::showOpenFormTab(const QString& tabName) {
    if (tabs_ == nullptr) {
        return false;
    }
    auto* view = dynamic_cast<FormView*>(tabs_->currentWidget());
    if (view == nullptr) {
        return false;
    }
    const QString name = tabName.trimmed().toLower();
    if (name == QStringLiteral("форма") || name == QStringLiteral("form")) {
        view->showFormTab();
        return true;
    }
    if (name == QStringLiteral("реквизиты") || name == QStringLiteral("attributes")) {
        view->showAttributesTab();
        return true;
    }
    if (name == QStringLiteral("команды") || name == QStringLiteral("commands")) {
        view->showCommandsTab();
        return true;
    }
    if (name == QStringLiteral("модуль") || name == QStringLiteral("module")) {
        view->showModuleTab();
        return true;
    }
    if (name == QStringLiteral("xml")) {
        view->showXmlTab();
        return true;
    }
    return false;
}

bool MainWindow::maybeCloseFormView(FormView* view) {
    if (view == nullptr || !view->isExternalEditing() || !view->isModuleModified()) {
        return true;
    }
    return QMessageBox::question(
               this, QStringLiteral("Несохранённый модуль"),
               QStringLiteral("Модуль формы «%1» изменён. Закрыть без сохранения?")
                   .arg(view->formTitle()),
               QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
}

bool MainWindow::confirmDiscardOpenFormModules() {
    for (QWidget* widget : contentTabs_) {
        auto* view = dynamic_cast<FormView*>(widget);
        if (view != nullptr && !maybeCloseFormView(view)) {
            return false;
        }
    }
    return true;
}

void MainWindow::addExternalTemplateFromTree(int categoryIndex, int objectIndex) {
    if (cfReader_ == nullptr) {
        return;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (!isExternalConfiguration(configuration) || categoryIndex < 0 ||
        categoryIndex >= static_cast<int>(configuration.categories.size()) ||
        objectIndex < 0 ||
        objectIndex >= static_cast<int>(configuration.categories[categoryIndex].objects.size())) {
        return;
    }
    const v8::metadata::cf::Object& object =
        configuration.categories[categoryIndex].objects[objectIndex];
    if (!v8::metadata::isTemplateOwnerKind(object.typeTitle)) {
        return;
    }
    const std::u16string ownerKind = object.typeTitle;
    const std::u16string ownerName = object.name;

    TemplateDialog dialog(this);
    dialog.setExternalObjectMode();
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const TemplateForm form = dialog.form();
    if (form.name.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Новый макет"),
                             QStringLiteral("Укажите имя макета"));
        return;
    }
    const std::optional<v8::metadata::cf::ExternalTemplateKind> kind =
        templateKindFromTypeName(form.type);
    if (!kind.has_value()) {
        QMessageBox::warning(this, QStringLiteral("Новый макет"),
                             QStringLiteral("Этот вид макета не поддерживается для "
                                            "внешнего объекта."));
        return;
    }
    std::vector<std::uint8_t> body;
    if (*kind == v8::metadata::cf::ExternalTemplateKind::SpreadsheetDocument) {
        v8::mxl::EditSession session;
        std::u16string creationError;
        if (!v8::mxl::EditSession::createEmpty(0, 0, &session, &creationError) ||
            !session.toBytes(&body, &creationError)) {
            appendOutput(toQString(creationError));
            QMessageBox::warning(this, QStringLiteral("Новый макет"),
                                 toQString(creationError));
            return;
        }
    } else if (!form.noBody) {
        // Нетабличные типы хранят тело как есть (у BinaryData библиотека сама
        // оборачивает байты в платформенный base64-контейнер), поэтому файл
        // тела выбирает пользователь.  С флажком «Без тела» файл не нужен:
        // API допускает макет без элемента `<uuid>.0`.
        const QString bodyPath = QFileDialog::getOpenFileName(
            this, QStringLiteral("Тело макета «%1»").arg(form.name),
            QFileInfo(cfPath_).absolutePath(), QStringLiteral("Все файлы (*)"));
        if (bodyPath.isEmpty()) {
            return;
        }
        QFile bodyFile(bodyPath);
        if (!bodyFile.open(QIODevice::ReadOnly)) {
            QMessageBox::warning(this, QStringLiteral("Новый макет"),
                                 QStringLiteral("Не удалось открыть файл тела макета:\n%1")
                                     .arg(bodyPath));
            return;
        }
        const QByteArray bytes = bodyFile.readAll();
        body.assign(bytes.begin(), bytes.end());
    }
    v8::metadata::cf::ExternalTemplateDraft draft;
    draft.name = form.name.toStdU16String();
    draft.synonym = form.synonym.toStdU16String();
    draft.comment = form.comment.toStdU16String();
    draft.kind = *kind;
    draft.body = body;
    const std::filesystem::path path(cfPath_.toStdU16String());
    cfReader_.reset();
    std::u16string failure;
    v8::metadata::cf::ExternalTemplateInfo result;
    const bool written =
        v8::metadata::cf::addExternalTemplate(path, draft, &result, &failure);
    reloadConfigurationSilently();
    if (!written) {
        appendOutput(toQString(failure));
        QMessageBox::warning(this, QStringLiteral("Новый макет"), toQString(failure));
        return;
    }
    appendOutput(QStringLiteral("Создан макет %1.%2 «%3» (%4).")
                     .arg(toQString(ownerKind), toQString(ownerName), toQString(result.name),
                          form.type));
    if (*kind != v8::metadata::cf::ExternalTemplateKind::SpreadsheetDocument) {
        statusBar()->showMessage(
            body.empty()
                ? QStringLiteral("Макет «%1» создан без тела (тип %2).")
                      .arg(toQString(result.name), form.type)
                : QStringLiteral("Макет «%1» создан: тело типа %2 (%3 байт) правится вне "
                                 "конфигуратора")
                      .arg(toQString(result.name), form.type)
                      .arg(static_cast<qulonglong>(body.size())),
            6000);
        return;
    }
    BaseTemplateRef ref;
    ref.kind = ownerKind;
    ref.ownerName = ownerName;
    ref.name = result.name;
    ref.external = true;
    const QString title = toQString(result.name);
    const QString elementName = toQString(v8::metadata::cf::referencePayloadName(result.uuid));
    openTemplateTab(title, elementName, body, ref);
}

bool MainWindow::addCatalogAttribute(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Справочник") {
        return false;
    }
    CatalogAttributeDialog dialog(this);
    dialog.setReferenceTargets(catalogTargets(configuration));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::CatalogAttributeDraft draft;
    draft.catalog = object.name;
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.comment = dialog.comment().toStdU16String();
    draft.kind = dialog.kind();
    draft.length = static_cast<std::uint32_t>(dialog.length());
    draft.digits = static_cast<std::uint32_t>(dialog.digits());
    draft.fraction = static_cast<std::uint32_t>(dialog.fraction());
    if (dialog.kind() == v8::metadata::AttributeKind::Reference) {
        draft.referenceName = dialog.referenceName().toStdU16String();
    }
    QString message;
    QString error;
    if (!writeAttributeChange(true, toQString(object.name), draft,
                              v8::metadata::CatalogAttributeUpdate{}, &message, &error)) {
        appendOutput(error);
        statusBar()->showMessage(QStringLiteral("Реквизит не записан"));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит не записан"), error);
        }
        return false;
    }
    appendOutput(message);
    statusBar()->showMessage(QStringLiteral("Реквизит записан в неприменённую конфигурацию"));
    if (interactive) {
        QMessageBox box(QMessageBox::Question, QStringLiteral("Реквизит добавлен"),
                        message + QStringLiteral("\n\nОбновить конфигурацию базы данных сейчас?"),
                        QMessageBox::Yes | QMessageBox::No, this);
        box.button(QMessageBox::Yes)->setText(QStringLiteral("Обновить сейчас"));
        box.button(QMessageBox::No)->setText(QStringLiteral("Позже"));
        if (box.exec() == QMessageBox::Yes) {
            QString updateError;
            if (!updateDatabaseConfiguration(&updateError)) {
                QMessageBox::warning(this, QStringLiteral("Обновление конфигурации"), updateError);
            }
        }
    }
    return true;
}

bool MainWindow::editCatalogAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                      bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    const v8::metadata::cf::Section* attributes =
        object.section(v8::metadata::cf::SectionKind::Attributes);
    if (attributes == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(attributes->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = attributes->entries[entryIndex];

    v8::metadata::AttributeKind kind = v8::metadata::AttributeKind::String;
    int length = 20;
    int digits = 10;
    int fraction = 2;
    if (!parseTypeText(toQString(entry.typeText), &kind, &length, &digits, &fraction)) {
        QMessageBox::warning(this, QStringLiteral("Реквизит"),
                             QStringLiteral("Тип реквизита «%1» не поддерживается правкой.")
                                 .arg(toQString(entry.typeText)));
        return false;
    }

    CatalogAttributeDialog dialog(this);
    dialog.setReferenceTargets(catalogTargets(configuration));
    const QString existingReference =
        kind == v8::metadata::AttributeKind::Reference
            ? toQString(entry.typeText).section(QLatin1Char('.'), 1, 1)
            : QString();
    dialog.setExisting(toQString(entry.name), kind, length, digits, fraction,
                       toQString(entry.synonym), toQString(entry.comment), existingReference);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }

    v8::metadata::CatalogAttributeUpdate update;
    update.catalog = object.name;
    update.name = entry.name;
    if (dialog.name().toStdU16String() != entry.name) {
        update.newName = dialog.name().toStdU16String();
    }
    if (dialog.synonym().toStdU16String() != entry.synonym) {
        update.synonym = dialog.synonym().toStdU16String();
    }
    if (dialog.comment().toStdU16String() != entry.comment) {
        update.comment = dialog.comment().toStdU16String();
    }
    if (dialog.kind() != kind || dialog.length() != length || dialog.digits() != digits ||
        dialog.fraction() != fraction) {
        update.kind = dialog.kind();
        update.length = static_cast<std::uint32_t>(dialog.length());
        update.digits = static_cast<std::uint32_t>(dialog.digits());
        update.fraction = static_cast<std::uint32_t>(dialog.fraction());
    }
    QString message;
    QString error;
    if (!writeAttributeChange(false, toQString(object.name), v8::metadata::CatalogAttributeDraft{},
                              update, &message, &error)) {
        appendOutput(error);
        statusBar()->showMessage(QStringLiteral("Реквизит не записан"));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит не записан"), error);
        }
        return false;
    }
    appendOutput(message);
    statusBar()->showMessage(QStringLiteral("Реквизит записан в неприменённую конфигурацию"));
    if (interactive) {
        QMessageBox box(QMessageBox::Question, QStringLiteral("Реквизит изменён"),
                        message + QStringLiteral("\n\nОбновить конфигурацию базы данных сейчас?"),
                        QMessageBox::Yes | QMessageBox::No, this);
        box.button(QMessageBox::Yes)->setText(QStringLiteral("Обновить сейчас"));
        box.button(QMessageBox::No)->setText(QStringLiteral("Позже"));
        if (box.exec() == QMessageBox::Yes) {
            QString updateError;
            if (!updateDatabaseConfiguration(&updateError)) {
                QMessageBox::warning(this, QStringLiteral("Обновление конфигурации"), updateError);
            }
        }
    }
    return true;
}

bool MainWindow::addAttributeByName(const QString& catalog, const QString& name,
                                    const QString& typeText) {
    v8::metadata::CatalogAttributeDraft draft;
    draft.catalog = catalog.toStdU16String();
    draft.name = name.toStdU16String();
    draft.synonym = name.toStdU16String();
    v8::metadata::AttributeKind kind = v8::metadata::AttributeKind::String;
    int length = 20;
    int digits = 10;
    int fraction = 2;
    // Smoke-путь принимает и «Строка(25)», и краткую запись `string:25`.
    const QString brief = typeText.trimmed();
    if (brief.startsWith(QStringLiteral("ref"))) {
        kind = v8::metadata::AttributeKind::Reference;
        draft.referenceName =
            brief.section(QLatin1Char(':'), 1, 1).toStdU16String();
    } else if (brief.startsWith(QStringLiteral("string")) ||
        brief.startsWith(QStringLiteral("number")) || brief == QStringLiteral("date") ||
        brief == QStringLiteral("bool") || brief == QStringLiteral("boolean")) {
        const QString kindName = brief.section(QLatin1Char(':'), 0, 0);
        const QString tail = brief.section(QLatin1Char(':'), 1, 1);
        if (kindName == QStringLiteral("string")) {
            kind = v8::metadata::AttributeKind::String;
            if (!tail.isEmpty()) {
                length = tail.toInt();
            }
        } else if (kindName == QStringLiteral("number")) {
            kind = v8::metadata::AttributeKind::Number;
            if (!tail.isEmpty()) {
                digits = tail.section(QLatin1Char('.'), 0, 0).toInt();
                fraction = tail.section(QLatin1Char('.'), 1, 1).toInt();
            }
        } else if (kindName == QStringLiteral("date")) {
            kind = v8::metadata::AttributeKind::Date;
        } else {
            kind = v8::metadata::AttributeKind::Boolean;
        }
    } else if (!parseTypeText(typeText, &kind, &length, &digits, &fraction)) {
        statusBar()->showMessage(QStringLiteral("Неизвестный тип: ") + typeText);
        return false;
    }
    draft.kind = kind;
    draft.length = static_cast<std::uint32_t>(length);
    draft.digits = static_cast<std::uint32_t>(digits);
    draft.fraction = static_cast<std::uint32_t>(fraction);
    QString message;
    QString error;
    if (!writeAttributeChange(true, catalog, draft, v8::metadata::CatalogAttributeUpdate{}, &message,
                              &error)) {
        appendOutput(error);
        statusBar()->showMessage(error);
        return false;
    }
    appendOutput(message);
    return true;
}

bool MainWindow::writeDocumentAttributeChange(
    bool add, const v8::metadata::DocumentAttributeDraft& draft,
    const v8::metadata::DocumentAttributeUpdate& update, QString* message, QString* error) {
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        *error = QStringLiteral("База не открыта");
        return false;
    }
    // Reader держит файл базы открытым: запись заменяет его целиком (ADR-0024).
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        *error = toQString(failure);
        return false;
    }
    v8::metadata::AttributeResult result;
    const bool written =
        add ? v8::metadata::addDocumentAttribute(*editor, draft, &result, &failure)
            : v8::metadata::updateDocumentAttribute(*editor, update, &result, &failure);
    if (!written) {
        editor->discard();
        reloadConfigurationSilently();
        *error = toQString(failure);
        return false;
    }
    if (!editor->save(&failure)) {
        reloadConfigurationSilently();
        *error = toQString(failure);
        return false;
    }
    reloadConfigurationSilently();
    *message = QStringLiteral("Реквизит «%1» (%2) записан и применён без платформы 1С.")
                   .arg(toQString(result.name), toQString(result.typeText));
    return true;
}

bool MainWindow::addDocumentAttribute(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Документ") {
        return false;
    }
    CatalogAttributeDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Реквизит документа"));
    dialog.setReferenceTargets(documentAttributeTargets(configuration));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::DocumentAttributeDraft draft;
    draft.document = object.name;
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.comment = dialog.comment().toStdU16String();
    draft.kind = dialog.kind();
    draft.length = static_cast<std::uint32_t>(dialog.length());
    draft.digits = static_cast<std::uint32_t>(dialog.digits());
    draft.fraction = static_cast<std::uint32_t>(dialog.fraction());
    if (dialog.kind() == v8::metadata::AttributeKind::Reference) {
        draft.referenceName = dialog.referenceName().toStdU16String();
    }
    QString message;
    QString error;
    if (!writeDocumentAttributeChange(true, draft, v8::metadata::DocumentAttributeUpdate{},
                                      &message, &error)) {
        appendOutput(error);
        statusBar()->showMessage(QStringLiteral("Реквизит документа не записан"));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит документа"), error);
        }
        return false;
    }
    appendOutput(message);
    statusBar()->showMessage(QStringLiteral("Реквизит документа записан и применён"));
    return true;
}

bool MainWindow::editDocumentAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                       bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Документ") {
        return false;
    }
    const v8::metadata::cf::Section* attributes =
        object.section(v8::metadata::cf::SectionKind::Attributes);
    if (attributes == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(attributes->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = attributes->entries[entryIndex];
    v8::metadata::AttributeKind kind = v8::metadata::AttributeKind::String;
    int length = 20;
    int digits = 10;
    int fraction = 2;
    if (!parseTypeText(toQString(entry.typeText), &kind, &length, &digits, &fraction)) {
        QMessageBox::warning(this, QStringLiteral("Реквизит документа"),
                             QStringLiteral("Тип реквизита «%1» не поддерживается правкой.")
                                 .arg(toQString(entry.typeText)));
        return false;
    }
    CatalogAttributeDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Свойства реквизита документа"));
    dialog.setReferenceTargets(documentAttributeTargets(configuration));
    const QString existingReference =
        kind == v8::metadata::AttributeKind::Reference
            ? referenceTargetFromTypeText(toQString(entry.typeText))
            : QString();
    dialog.setExisting(toQString(entry.name), kind, length, digits, fraction,
                       toQString(entry.synonym), toQString(entry.comment), existingReference);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::DocumentAttributeUpdate update;
    update.document = object.name;
    update.name = entry.name;
    if (dialog.name().toStdU16String() != entry.name) {
        update.newName = dialog.name().toStdU16String();
    }
    if (dialog.synonym().toStdU16String() != entry.synonym) {
        update.synonym = dialog.synonym().toStdU16String();
    }
    if (dialog.comment().toStdU16String() != entry.comment) {
        update.comment = dialog.comment().toStdU16String();
    }
    if (dialog.kind() != kind || dialog.length() != length || dialog.digits() != digits ||
        dialog.fraction() != fraction) {
        update.kind = dialog.kind();
        update.length = static_cast<std::uint32_t>(dialog.length());
        update.digits = static_cast<std::uint32_t>(dialog.digits());
        update.fraction = static_cast<std::uint32_t>(dialog.fraction());
        if (dialog.kind() == v8::metadata::AttributeKind::Reference) {
            update.referenceName = dialog.referenceName().toStdU16String();
        }
    } else if (kind == v8::metadata::AttributeKind::Reference &&
               !existingReference.isEmpty() &&
               dialog.referenceName() != existingReference) {
        update.referenceName = dialog.referenceName().toStdU16String();
    }
    QString message;
    QString error;
    if (!writeDocumentAttributeChange(false, v8::metadata::DocumentAttributeDraft{}, update,
                                      &message, &error)) {
        appendOutput(error);
        statusBar()->showMessage(QStringLiteral("Реквизит документа не сохранён"));
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит документа"), error);
        }
        return false;
    }
    appendOutput(message);
    statusBar()->showMessage(QStringLiteral("Реквизит документа сохранён"));
    return true;
}

bool MainWindow::removeDocumentAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                         bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Документ") {
        return false;
    }
    const v8::metadata::cf::Section* attributes =
        object.section(v8::metadata::cf::SectionKind::Attributes);
    if (attributes == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(attributes->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = attributes->entries[entryIndex];
    if (interactive) {
        const QString question =
            QStringLiteral("Удалить реквизит «%1» из документа «%2»? Поле таблицы "
                           "и запись схемы будут убраны.")
                .arg(toQString(entry.name), toQString(object.name));
        if (QMessageBox::question(this, QStringLiteral("Удалить реквизит документа"), question,
                                  QMessageBox::Yes | QMessageBox::No) != QMessageBox::Yes) {
            return false;
        }
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит документа"), toQString(failure));
        }
        return false;
    }
    if (!v8::metadata::removeDocumentAttribute(*editor, object.name, entry.name, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит документа"), toQString(failure));
        }
        return false;
    }
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Реквизит документа «%1» удалён и применён без платформы 1С.")
                     .arg(toQString(entry.name)));
    return true;
}

bool MainWindow::addDocumentJournalColumn(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Журнал документов") {
        return false;
    }
    JournalColumnDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::DocumentJournalColumnDraft draft;
    draft.journal = object.name;
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.comment = dialog.comment().toStdU16String();
    for (const QString& reference : dialog.references()) {
        draft.references.push_back(reference.toStdU16String());
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    // Reader держит файл базы открытым: запись заменяет его целиком (ADR-0024).
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Графа журнала"), toQString(failure));
        }
        return false;
    }
    v8::metadata::DocumentJournalColumnInfo result;
    if (!v8::metadata::addDocumentJournalColumn(*editor, draft, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Графа журнала"), toQString(failure));
        }
        return false;
    }
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Графа журнала «%1» создана и применена без платформы 1С.")
                     .arg(toQString(result.name)));
    statusBar()->showMessage(QStringLiteral("Графа журнала записана и применена"));
    return true;
}

bool MainWindow::editDocumentJournalColumn(int categoryIndex, int objectIndex, int entryIndex,
                                           bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Журнал документов") {
        return false;
    }
    const v8::metadata::cf::Section* columns =
        object.section(v8::metadata::cf::SectionKind::JournalColumns);
    if (columns == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(columns->entries.size())) {
        return false;
    }
    const std::u16string journalName = object.name;
    const std::u16string columnName = columns->entries[entryIndex].name;
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    // В дереве видны только имя, синоним и комментарий графы, а ссылки на
    // реквизиты — нет: читаем графу тем же путём, что и движок записи, чтобы
    // диалог показал пути `Document.<имя>.Attribute.<имя>` из файла.
    std::vector<v8::metadata::DocumentJournalColumnInfo> listed;
    std::u16string failure;
    if (!v8::metadata::listDocumentJournalColumns(database, journalName, &listed, &failure)) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Графа журнала"), toQString(failure));
        }
        return false;
    }
    v8::metadata::DocumentJournalColumnInfo column;
    bool found = false;
    for (const v8::metadata::DocumentJournalColumnInfo& candidate : listed) {
        if (toQString(candidate.name).compare(toQString(columnName), Qt::CaseInsensitive) == 0) {
            column = candidate;
            found = true;
            break;
        }
    }
    if (!found) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Графа журнала"),
                                 QStringLiteral("Графа «%1» не найдена в журнале.")
                                     .arg(toQString(columnName)));
        }
        return false;
    }
    QStringList references;
    for (const std::u16string& reference : column.references) {
        references << toQString(reference);
    }
    JournalColumnDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Свойства графы"));
    dialog.setValues(toQString(column.name), toQString(column.synonym), toQString(column.comment),
                     references);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::DocumentJournalColumnUpdate update;
    update.journal = journalName;
    update.name = column.name;
    if (dialog.name().toStdU16String() != column.name) {
        update.newName = dialog.name().toStdU16String();
    }
    if (dialog.synonym().toStdU16String() != column.synonym) {
        update.synonym = dialog.synonym().toStdU16String();
    }
    if (dialog.comment().toStdU16String() != column.comment) {
        update.comment = dialog.comment().toStdU16String();
    }
    if (dialog.references() != references) {
        std::vector<std::u16string> wanted;
        for (const QString& reference : dialog.references()) {
            wanted.push_back(reference.toStdU16String());
        }
        update.references = std::move(wanted);
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Графа журнала"), toQString(failure));
        }
        return false;
    }
    v8::metadata::DocumentJournalColumnInfo result;
    if (!v8::metadata::updateDocumentJournalColumn(*editor, update, &result, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Графа журнала"), toQString(failure));
        }
        return false;
    }
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Графа журнала «%1» сохранена и применена без платформы 1С.")
                     .arg(toQString(result.name)));
    statusBar()->showMessage(QStringLiteral("Графа журнала сохранена"));
    return true;
}

bool MainWindow::removeDocumentJournalColumn(int categoryIndex, int objectIndex, int entryIndex,
                                             bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Журнал документов") {
        return false;
    }
    const v8::metadata::cf::Section* columns =
        object.section(v8::metadata::cf::SectionKind::JournalColumns);
    if (columns == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(columns->entries.size())) {
        return false;
    }
    const std::u16string journalName = object.name;
    const std::u16string columnName = columns->entries[entryIndex].name;
    if (interactive) {
        const QString question =
            QStringLiteral("Удалить графу «%1» из журнала «%2»? Поле таблицы "
                           "и запись схемы будут убраны.")
                .arg(toQString(columnName), toQString(journalName));
        if (QMessageBox::question(this, QStringLiteral("Удалить графу журнала"), question,
                                  QMessageBox::Yes | QMessageBox::No) != QMessageBox::Yes) {
            return false;
        }
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Графа журнала"), toQString(failure));
        }
        return false;
    }
    if (!v8::metadata::removeDocumentJournalColumn(*editor, journalName, columnName, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Графа журнала"), toQString(failure));
        }
        return false;
    }
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Графа журнала «%1» удалена и применена без платформы 1С.")
                     .arg(toQString(columnName)));
    statusBar()->showMessage(QStringLiteral("Графа журнала удалена"));
    return true;
}

bool MainWindow::addDocumentTabularSection(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Документ") {
        return false;
    }
    bool accepted = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Новая табличная часть документа"), QStringLiteral("Имя:"),
        QLineEdit::Normal, QString(), &accepted)
                             .trimmed();
    if (!accepted || name.isEmpty()) {
        return false;
    }
    // configuration живёт в cfReader_: после сброса имя документа нужно копией.
    const std::u16string documentName = object.name;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), options,
            &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Табличная часть документа"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::DocumentTabularSectionDraft draft;
    draft.document = documentName;
    draft.name = name.toStdU16String();
    draft.synonym = draft.name;
    v8::metadata::DocumentTabularSectionInfo result;
    if (!v8::metadata::addDocumentTabularSection(*database, draft, &result, &failure) ||
        !database->save(&failure)) {
        database->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Табличная часть документа"),
                                 toQString(failure));
        }
        return false;
    }
    reloadConfigurationSilently();
    QString message =
        QStringLiteral("Табличная часть «%1» документа «%2» создана и применена без платформы "
                       "1С.")
            .arg(name, toQString(documentName));
    if (!result.tableName.empty()) {
        message += QStringLiteral(" Таблица: ") + toQString(result.tableName) + QLatin1Char('.');
    }
    appendOutput(message);
    statusBar()->showMessage(QStringLiteral("Табличная часть документа записана и применена"));
    return true;
}

bool MainWindow::removeDocumentTabularSection(int categoryIndex, int objectIndex, int entryIndex,
                                              bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Документ") {
        return false;
    }
    const v8::metadata::cf::Section* sections =
        object.section(v8::metadata::cf::SectionKind::TabularSections);
    if (sections == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(sections->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = sections->entries[entryIndex];
    if (interactive) {
        const QString question =
            QStringLiteral("Удалить табличную часть «%1»?\n\n"
                           "Из конфигурации она исчезнет; физическая таблица останется в базе, "
                           "как и у платформы.")
                .arg(toQString(entry.name));
        if (QMessageBox::question(this, QStringLiteral("Удалить табличную часть"), question,
                                  QMessageBox::Yes | QMessageBox::No) != QMessageBox::Yes) {
            return false;
        }
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    const std::u16string documentName = object.name;
    const std::u16string sectionName = entry.name;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Табличная часть документа"),
                                 toQString(failure));
        }
        return false;
    }
    if (!v8::metadata::removeDocumentTabularSection(*editor, documentName, sectionName,
                                                    &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Табличная часть документа"),
                                 toQString(failure));
        }
        return false;
    }
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Табличная часть «%1» удалена из описателя документа «%2».")
                     .arg(toQString(sectionName), toQString(documentName)));
    return true;
}

bool MainWindow::addDocumentTabularAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                             bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Документ") {
        return false;
    }
    const v8::metadata::cf::Section* sections =
        object.section(v8::metadata::cf::SectionKind::TabularSections);
    if (sections == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(sections->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = sections->entries[entryIndex];
    CatalogAttributeDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Реквизит табличной части"));
    dialog.setReferenceTargets(documentAttributeTargets(configuration));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::DocumentAttributeDraft draft;
    draft.document = object.name;
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.comment = dialog.comment().toStdU16String();
    draft.kind = dialog.kind();
    draft.length = static_cast<std::uint32_t>(dialog.length());
    draft.digits = static_cast<std::uint32_t>(dialog.digits());
    draft.fraction = static_cast<std::uint32_t>(dialog.fraction());
    if (dialog.kind() == v8::metadata::AttributeKind::Reference) {
        draft.referenceName = dialog.referenceName().toStdU16String();
    }
    const std::u16string documentName = object.name;
    const std::u16string sectionName = entry.name;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), options,
            &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ документа"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::AttributeResult result;
    if (!v8::metadata::addDocumentTabularAttribute(*database, documentName, sectionName, draft,
                                                   &result, &failure) ||
        !database->save(&failure)) {
        database->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ документа"),
                                 toQString(failure));
        }
        return false;
    }
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Реквизит «%1» (%2) добавлен в ТЧ «%3» и применён без платформы.")
                     .arg(toQString(result.name), toQString(result.typeText),
                          toQString(sectionName)));
    return true;
}

bool MainWindow::editDocumentTabularAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                              int childIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Документ") {
        return false;
    }
    const v8::metadata::cf::Section* sections =
        object.section(v8::metadata::cf::SectionKind::TabularSections);
    if (sections == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(sections->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = sections->entries[entryIndex];
    if (childIndex < 0 || childIndex >= static_cast<int>(entry.children.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& child = entry.children[childIndex];
    v8::metadata::AttributeKind kind = v8::metadata::AttributeKind::String;
    int length = 20;
    int digits = 10;
    int fraction = 2;
    if (!parseTypeText(toQString(child.typeText), &kind, &length, &digits, &fraction)) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ"),
                                 QStringLiteral("Тип реквизита «%1» не поддерживается правкой.")
                                     .arg(toQString(child.typeText)));
        }
        return false;
    }
    CatalogAttributeDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Реквизит табличной части"));
    dialog.setReferenceTargets(documentAttributeTargets(configuration));
    const QString existingReference =
        kind == v8::metadata::AttributeKind::Reference
            ? toQString(child.typeText).section(QLatin1Char('.'), 1, 1)
            : QString();
    dialog.setExisting(toQString(child.name), kind, length, digits, fraction,
                       toQString(child.synonym), toQString(child.comment), existingReference);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::DocumentAttributeUpdate update;
    update.document = object.name;
    update.name = child.name;
    update.newName = dialog.name().toStdU16String();
    update.synonym = dialog.synonym().toStdU16String();
    update.comment = dialog.comment().toStdU16String();
    update.kind = dialog.kind();
    update.length = static_cast<std::uint32_t>(dialog.length());
    update.digits = static_cast<std::uint32_t>(dialog.digits());
    update.fraction = static_cast<std::uint32_t>(dialog.fraction());
    if (dialog.kind() == v8::metadata::AttributeKind::Reference) {
        update.referenceName = dialog.referenceName().toStdU16String();
    }
    const std::u16string documentName = object.name;
    const std::u16string sectionName = entry.name;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), options,
            &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ документа"),
                                 toQString(failure));
        }
        return false;
    }
    v8::metadata::AttributeResult result;
    if (!v8::metadata::updateDocumentTabularAttribute(*database, documentName, sectionName,
                                                      update, &result, &failure) ||
        !database->save(&failure)) {
        database->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ документа"),
                                 toQString(failure));
        }
        return false;
    }
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Реквизит «%1» (%2) ТЧ «%3» сохранён и применён без платформы.")
                     .arg(toQString(result.name), toQString(result.typeText),
                          toQString(sectionName)));
    return true;
}

bool MainWindow::removeDocumentTabularAttribute(int categoryIndex, int objectIndex, int entryIndex,
                                                int childIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Документ") {
        return false;
    }
    const v8::metadata::cf::Section* sections =
        object.section(v8::metadata::cf::SectionKind::TabularSections);
    if (sections == nullptr || entryIndex < 0 ||
        entryIndex >= static_cast<int>(sections->entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& entry = sections->entries[entryIndex];
    if (childIndex < 0 || childIndex >= static_cast<int>(entry.children.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& child = entry.children[childIndex];
    if (interactive) {
        const QString question =
            QStringLiteral("Удалить реквизит «%1» из ТЧ «%2»? Поле таблицы и запись схемы будут "
                           "убраны.")
                .arg(toQString(child.name), toQString(entry.name));
        if (QMessageBox::question(this, QStringLiteral("Удалить реквизит ТЧ"), question,
                                  QMessageBox::Yes | QMessageBox::No) != QMessageBox::Yes) {
            return false;
        }
    }
    const std::filesystem::path database =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (database.empty()) {
        return false;
    }
    const std::u16string documentName = object.name;
    const std::u16string sectionName = entry.name;
    const std::u16string attributeName = child.name;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(database, options, &failure);
    if (editor == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ документа"),
                                 toQString(failure));
        }
        return false;
    }
    if (!v8::metadata::removeDocumentTabularAttribute(*editor, documentName, sectionName,
                                                      attributeName, &failure) ||
        !editor->save(&failure)) {
        editor->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ документа"),
                                 toQString(failure));
        }
        return false;
    }
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Реквизит «%1» удалён из ТЧ «%2» и применён без платформы.")
                     .arg(toQString(attributeName), toQString(sectionName)));
    return true;
}

bool MainWindow::addDocumentTabularByName(const QString& document, const QString& section) {
    v8::metadata::DocumentTabularSectionDraft draft;
    draft.document = document.toStdU16String();
    draft.name = section.toStdU16String();
    draft.synonym = draft.name;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), options,
            &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    v8::metadata::DocumentTabularSectionInfo result;
    if (!v8::metadata::addDocumentTabularSection(*database, draft, &result, &failure) ||
        !database->save(&failure)) {
        database->discard();
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    reloadConfigurationSilently();
    QString message = QStringLiteral("Табличная часть «%1» документа «%2» создана").arg(section);
    message += QStringLiteral(" и применена без платформы 1С.");
    if (!result.tableName.empty()) {
        message += QStringLiteral(" Таблица: ") + toQString(result.tableName) + QLatin1Char('.');
    }
    appendOutput(message);
    return true;
}

bool MainWindow::addDocumentFormByName(const QString& document, const QString& name,
                                       const QString& synonym) {
    const std::filesystem::path databasePath =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (databasePath.empty()) {
        appendOutput(QStringLiteral("Не удалось определить файл базы"));
        return false;
    }
    v8::metadata::DocumentFormDraft draft;
    draft.document = document.toStdU16String();
    draft.name = name.toStdU16String();
    draft.synonym = synonym.toStdU16String();
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(databasePath, options, &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    std::u16string formUuid;
    if (!v8::metadata::addDocumentForm(*database, draft, &formUuid, &failure) ||
        !database->save(&failure)) {
        database->discard();
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    v8::metadata::invalidatePlatformCache(databasePath, &failure);
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Форма «%1» документа «%2» создана и применена без платформы")
                     .arg(name, document));
    return true;
}

bool MainWindow::addDocumentJournalColumnByName(const QString& journal, const QString& name,
                                                const QString& references) {
    v8::metadata::DocumentJournalColumnDraft draft;
    draft.journal = journal.toStdU16String();
    draft.name = name.toStdU16String();
    draft.synonym = name.toStdU16String();
    const QStringList paths =
        references.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    for (const QString& path : paths) {
        draft.references.push_back(path.trimmed().toStdU16String());
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), options,
            &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    v8::metadata::DocumentJournalColumnInfo result;
    if (!v8::metadata::addDocumentJournalColumn(*database, draft, &result, &failure) ||
        !database->save(&failure)) {
        database->discard();
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    reloadConfigurationSilently();
    QString message = QStringLiteral("Графа «%1» журнала «%2» создана").arg(name, journal);
    message += QStringLiteral(" и применена без платформы 1С.");
    appendOutput(message);
    return true;
}

bool MainWindow::addDocumentAttributeByName(const QString& document, const QString& name,
                                            const QString& typeText) {
    v8::metadata::DocumentAttributeDraft draft;
    draft.document = document.toStdU16String();
    draft.name = name.toStdU16String();
    draft.synonym = name.toStdU16String();
    v8::metadata::AttributeKind kind = v8::metadata::AttributeKind::String;
    int length = 20;
    int digits = 10;
    int fraction = 2;
    const QString brief = typeText.trimmed();
    if (brief.startsWith(QStringLiteral("ref"))) {
        kind = v8::metadata::AttributeKind::Reference;
        draft.referenceName = brief.section(QLatin1Char(':'), 1, 1).toStdU16String();
    } else if (brief.startsWith(QStringLiteral("string")) ||
               brief.startsWith(QStringLiteral("number")) || brief == QStringLiteral("date") ||
               brief == QStringLiteral("bool") || brief == QStringLiteral("boolean")) {
        const QString kindName = brief.section(QLatin1Char(':'), 0, 0);
        const QString tail = brief.section(QLatin1Char(':'), 1, 1);
        if (kindName == QStringLiteral("string")) {
            kind = v8::metadata::AttributeKind::String;
            if (!tail.isEmpty()) {
                length = tail.toInt();
            }
        } else if (kindName == QStringLiteral("number")) {
            kind = v8::metadata::AttributeKind::Number;
            if (!tail.isEmpty()) {
                digits = tail.section(QLatin1Char('.'), 0, 0).toInt();
                fraction = tail.section(QLatin1Char('.'), 1, 1).toInt();
            }
        } else if (kindName == QStringLiteral("date")) {
            kind = v8::metadata::AttributeKind::Date;
        } else {
            kind = v8::metadata::AttributeKind::Boolean;
        }
    } else if (!parseTypeText(typeText, &kind, &length, &digits, &fraction)) {
        statusBar()->showMessage(QStringLiteral("Неизвестный тип: ") + typeText);
        return false;
    }
    draft.kind = kind;
    draft.length = static_cast<std::uint32_t>(length);
    draft.digits = static_cast<std::uint32_t>(digits);
    draft.fraction = static_cast<std::uint32_t>(fraction);
    QString message;
    QString error;
    if (!writeDocumentAttributeChange(true, draft, v8::metadata::DocumentAttributeUpdate{},
                                      &message, &error)) {
        appendOutput(error);
        statusBar()->showMessage(error);
        return false;
    }
    appendOutput(message);
    return true;
}

bool MainWindow::addTabularSection(int categoryIndex, int objectIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    const v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (object.typeTitle != u"Справочник") {
        return false;
    }
    bool accepted = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("Новая табличная часть"), QStringLiteral("Имя:"), QLineEdit::Normal,
        QString(), &accepted)
                             .trimmed();
    if (!accepted || name.isEmpty()) {
        return false;
    }
    // Ссылки в configuration живут в cfReader_: после сброса имя справочника
    // нужно иметь копией, иначе обращение к object.name — use-after-free.
    const std::u16string catalogName = object.name;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), options,
            &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Табличная часть"), toQString(failure));
        }
        return false;
    }
    v8::metadata::TabularSectionDraft draft;
    draft.catalog = catalogName;
    draft.name = name.toStdU16String();
    draft.synonym = draft.name;
    v8::metadata::TabularSectionResult result;
    if (!v8::metadata::addTabularSection(*database, draft, &result, &failure) ||
        !database->save(&failure)) {
        database->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Табличная часть"), toQString(failure));
        }
        return false;
    }
    // Редактор держит файл базы: отпускаем его до открытия нового, иначе
    // «Обновить БД» не сможет заблокировать файл (Windows sharing violation).
    database.reset();
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Табличная часть «%1» добавлена в справочник «%2»")
                    .arg(name, toQString(catalogName)));
    statusBar()->showMessage(
        QStringLiteral("Табличная часть записана в неприменённую конфигурацию"));
    if (interactive) {
        QMessageBox box(QMessageBox::Question, QStringLiteral("Табличная часть добавлена"),
                        QStringLiteral("Обновить конфигурацию базы данных сейчас?"),
                        QMessageBox::Yes | QMessageBox::No, this);
        box.button(QMessageBox::Yes)->setText(QStringLiteral("Обновить сейчас"));
        box.button(QMessageBox::No)->setText(QStringLiteral("Позже"));
        if (box.exec() == QMessageBox::Yes) {
            QString updateError;
            if (!updateDatabaseConfiguration(&updateError)) {
                QMessageBox::warning(this, QStringLiteral("Обновление конфигурации"),
                                     updateError);
            }
        }
    }
    return true;
}

bool MainWindow::removeTabularSection(int categoryIndex, int objectIndex, int sectionIndex,
                                      bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (sectionIndex < 0 || sectionIndex >= static_cast<int>(object.sections.size())) {
        return false;
    }
    v8::metadata::cf::Section& section = object.sections[sectionIndex];
    if (section.kind != v8::metadata::cf::SectionKind::TabularSections ||
        static_cast<int>(section.entries.size()) != 1) {
        return false;
    }
    const QString sectionName = toQString(section.entries.front().name);
    const std::u16string catalogName = object.name;
    const std::u16string sectionName16 = section.entries.front().name;
    if (interactive) {
        QMessageBox box(QMessageBox::Question, QStringLiteral("Удалить табличную часть"),
                        QStringLiteral("Удалить табличную часть «%1»?\n\n"
                                       "Из конфигурации она исчезнет; физическая таблица "
                                       "останется в базе, как и у платформы.")
                            .arg(sectionName),
                        QMessageBox::Yes | QMessageBox::No, this);
        box.button(QMessageBox::Yes)->setText(QStringLiteral("Удалить"));
        box.button(QMessageBox::No)->setText(QStringLiteral("Отмена"));
        if (box.exec() != QMessageBox::Yes) {
            return false;
        }
    }
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), options,
            &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Табличная часть"), toQString(failure));
        }
        return false;
    }
    if (!v8::metadata::removeTabularSection(*database, catalogName, sectionName16,
                                            &failure) ||
        !database->save(&failure)) {
        database->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Табличная часть"), toQString(failure));
        }
        return false;
    }
    // Редактор держит файл базы: отпускаем его до открытия нового, иначе
    // «Обновить БД» не сможет заблокировать файл (Windows sharing violation).
    database.reset();
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Табличная часть «%1» удалена").arg(sectionName));
    if (interactive) {
        QMessageBox box(QMessageBox::Question, QStringLiteral("Табличная часть удалена"),
                        QStringLiteral("Обновить конфигурацию базы данных сейчас?"),
                        QMessageBox::Yes | QMessageBox::No, this);
        box.button(QMessageBox::Yes)->setText(QStringLiteral("Обновить сейчас"));
        box.button(QMessageBox::No)->setText(QStringLiteral("Позже"));
        if (box.exec() == QMessageBox::Yes) {
            QString updateError;
            if (!updateDatabaseConfiguration(&updateError)) {
                QMessageBox::warning(this, QStringLiteral("Обновление конфигурации"),
                                     updateError);
            }
        }
    }
    return true;
}

bool MainWindow::addTabularSectionAttribute(int categoryIndex, int objectIndex, int sectionIndex,
                                            bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (sectionIndex < 0 || sectionIndex >= static_cast<int>(object.sections.size())) {
        return false;
    }
    v8::metadata::cf::Section& section = object.sections[sectionIndex];
    if (section.kind != v8::metadata::cf::SectionKind::TabularSections ||
        static_cast<int>(section.entries.size()) != 1) {
        return false;
    }
    const std::u16string sectionName = section.entries.front().name;
    CatalogAttributeDialog dialog(this);
    dialog.setReferenceTargets(catalogTargets(configuration));
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::CatalogAttributeDraft draft;
    draft.name = dialog.name().toStdU16String();
    draft.synonym = dialog.synonym().toStdU16String();
    draft.comment = dialog.comment().toStdU16String();
    draft.kind = dialog.kind();
    draft.length = static_cast<std::uint32_t>(dialog.length());
    draft.digits = static_cast<std::uint32_t>(dialog.digits());
    draft.fraction = static_cast<std::uint32_t>(dialog.fraction());
    if (dialog.kind() == v8::metadata::AttributeKind::Reference) {
        draft.referenceName = dialog.referenceName().toStdU16String();
    }
    const std::u16string catalogName = object.name;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), options,
            &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        return false;
    }
    v8::metadata::AttributeResult result;
    if (!v8::metadata::addTabularSectionAttribute(*database, catalogName, sectionName, draft,
                                                  &result, &failure) ||
        !database->save(&failure)) {
        database->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ"), toQString(failure));
        }
        return false;
    }
    // Редактор держит файл базы: отпускаем его до открытия нового, иначе
    // «Обновить БД» не сможет заблокировать файл (Windows sharing violation).
    database.reset();
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Реквизит «%1» добавлен в табличную часть «%2»")
                    .arg(toQString(result.name), toQString(sectionName)));
    if (interactive) {
        QMessageBox box(QMessageBox::Question, QStringLiteral("Реквизит добавлен"),
                        QStringLiteral("Обновить конфигурацию базы данных сейчас?"),
                        QMessageBox::Yes | QMessageBox::No, this);
        box.button(QMessageBox::Yes)->setText(QStringLiteral("Обновить сейчас"));
        box.button(QMessageBox::No)->setText(QStringLiteral("Позже"));
        if (box.exec() == QMessageBox::Yes) {
            QString updateError;
            if (!updateDatabaseConfiguration(&updateError)) {
                QMessageBox::warning(this, QStringLiteral("Обновление конфигурации"),
                                     updateError);
            }
        }
    }
    return true;
}

bool MainWindow::editTabularSectionAttribute(int categoryIndex, int objectIndex, int sectionIndex,
                                             int entryIndex, int childIndex, bool interactive) {
    if (cfReader_ == nullptr) {
        return false;
    }
    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return false;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return false;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    if (sectionIndex < 0 || sectionIndex >= static_cast<int>(object.sections.size())) {
        return false;
    }
    v8::metadata::cf::Section& section = object.sections[sectionIndex];
    if (section.kind != v8::metadata::cf::SectionKind::TabularSections || entryIndex < 0 ||
        entryIndex >= static_cast<int>(section.entries.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& sectionEntry = section.entries[entryIndex];
    if (childIndex < 0 || childIndex >= static_cast<int>(sectionEntry.children.size())) {
        return false;
    }
    const v8::metadata::cf::Entry& child = sectionEntry.children[childIndex];
    v8::metadata::AttributeKind kind = v8::metadata::AttributeKind::String;
    int length = 20;
    int digits = 10;
    int fraction = 2;
    if (!parseTypeText(toQString(child.typeText), &kind, &length, &digits, &fraction)) {
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ"),
                                 QStringLiteral("Тип реквизита «%1» не поддерживается правкой.")
                                     .arg(toQString(child.typeText)));
        }
        return false;
    }
    CatalogAttributeDialog dialog(this);
    dialog.setReferenceTargets(catalogTargets(configuration));
    const QString existingReference =
        kind == v8::metadata::AttributeKind::Reference
            ? toQString(child.typeText).section(QLatin1Char('.'), 1, 1)
            : QString();
    dialog.setExisting(toQString(child.name), kind, length, digits, fraction,
                       toQString(child.synonym), toQString(child.comment), existingReference);
    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }
    v8::metadata::CatalogAttributeUpdate update;
    update.name = child.name;
    update.newName = dialog.name().toStdU16String();
    update.synonym = dialog.synonym().toStdU16String();
    update.comment = dialog.comment().toStdU16String();
    update.kind = dialog.kind();
    update.length = static_cast<std::uint32_t>(dialog.length());
    update.digits = static_cast<std::uint32_t>(dialog.digits());
    update.fraction = static_cast<std::uint32_t>(dialog.fraction());
    if (dialog.kind() == v8::metadata::AttributeKind::Reference) {
        update.referenceName = dialog.referenceName().toStdU16String();
    }
    const std::u16string catalogName = object.name;
    const std::u16string sectionName = sectionEntry.name;
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), options,
            &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        return false;
    }
    v8::metadata::AttributeResult result;
    if (!v8::metadata::updateTabularSectionAttribute(*database, catalogName, sectionName,
                                                     update, &result, &failure) ||
        !database->save(&failure)) {
        database->discard();
        reloadConfigurationSilently();
        if (interactive) {
            QMessageBox::warning(this, QStringLiteral("Реквизит ТЧ"), toQString(failure));
        }
        return false;
    }
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Реквизит «%1» обновлён").arg(toQString(result.name)));
    return true;
}

bool MainWindow::addTabularSectionByName(const QString& catalog, const QString& section) {
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), options,
            &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    v8::metadata::TabularSectionDraft draft;
    draft.catalog = catalog.toStdU16String();
    draft.name = section.toStdU16String();
    draft.synonym = draft.name;
    v8::metadata::TabularSectionResult result;
    if (!v8::metadata::addTabularSection(*database, draft, &result, &failure) ||
        !database->save(&failure)) {
        database->discard();
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Табличная часть «%1» добавлена в справочник «%2»")
                    .arg(section, catalog));
    return true;
}

bool MainWindow::removeTabularSectionByName(const QString& catalog, const QString& section) {
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), options,
            &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    if (!v8::metadata::removeTabularSection(*database, catalog.toStdU16String(),
                                            section.toStdU16String(), &failure) ||
        !database->save(&failure)) {
        database->discard();
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Табличная часть «%1» удалена").arg(section));
    return true;
}

bool MainWindow::addTabularSectionAttributeByName(const QString& catalog, const QString& section,
                                                  const QString& name,
                                                  const QString& typeText) {
    v8::metadata::AttributeKind kind = v8::metadata::AttributeKind::String;
    int length = 20;
    int digits = 10;
    int fraction = 2;
    const QString brief = typeText.trimmed();
    QString referenceName;
    if (brief.startsWith(QStringLiteral("ref"))) {
        kind = v8::metadata::AttributeKind::Reference;
        referenceName = brief.section(QLatin1Char(':'), 1, 1);
    } else if (brief.startsWith(QStringLiteral("string")) ||
        brief.startsWith(QStringLiteral("number")) || brief == QStringLiteral("date") ||
        brief == QStringLiteral("bool") || brief == QStringLiteral("boolean")) {
        const QString kindName = brief.section(QLatin1Char(':'), 0, 0);
        const QString tail = brief.section(QLatin1Char(':'), 1, 1);
        if (kindName == QStringLiteral("string")) {
            kind = v8::metadata::AttributeKind::String;
            if (!tail.isEmpty()) {
                length = tail.toInt();
            }
        } else if (kindName == QStringLiteral("number")) {
            kind = v8::metadata::AttributeKind::Number;
            if (!tail.isEmpty()) {
                digits = tail.section(QLatin1Char('.'), 0, 0).toInt();
                fraction = tail.section(QLatin1Char('.'), 1, 1).toInt();
            }
        } else if (kindName == QStringLiteral("date")) {
            kind = v8::metadata::AttributeKind::Date;
        } else {
            kind = v8::metadata::AttributeKind::Boolean;
        }
    } else if (!parseTypeText(typeText, &kind, &length, &digits, &fraction)) {
        statusBar()->showMessage(QStringLiteral("Неизвестный тип: ") + typeText);
        return false;
    }
    v8::metadata::CatalogAttributeDraft draft;
    draft.name = name.toStdU16String();
    draft.synonym = draft.name;
    draft.kind = kind;
    draft.length = static_cast<std::uint32_t>(length);
    draft.digits = static_cast<std::uint32_t>(digits);
    draft.fraction = static_cast<std::uint32_t>(fraction);
    draft.referenceName = referenceName.toStdU16String();
    cfReader_.reset();
    v8::storage::WriteOptions options;
    std::u16string failure;
    const std::unique_ptr<v8::storage::DatabaseEditor> database =
        v8::storage::DatabaseEditor::open(
            CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), options,
            &failure);
    if (database == nullptr) {
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    v8::metadata::AttributeResult result;
    if (!v8::metadata::addTabularSectionAttribute(*database, catalog.toStdU16String(),
                                                  section.toStdU16String(), draft, &result,
                                                  &failure) ||
        !database->save(&failure)) {
        database->discard();
        reloadConfigurationSilently();
        appendOutput(toQString(failure));
        return false;
    }
    reloadConfigurationSilently();
    appendOutput(QStringLiteral("Реквизит «%1» добавлен в табличную часть «%2»")
                    .arg(name, section));
    return true;
}

namespace {

/// Установленная платформа: версия, путь к толстому клиенту/конфигуратору и
/// разрядность.  Один каталог версии может быть установлен и в x86, и в x64.
struct PlatformInstallation {
    QVersionNumber version;
    QString executable;
    QString architecture;
};

std::vector<PlatformInstallation> installedPlatforms() {
    const QStringList roots = {QStringLiteral("C:/Program Files/1cv8"),
                               QStringLiteral("C:/Program Files (x86)/1cv8")};
    std::vector<PlatformInstallation> result;
    for (const QString& root : roots) {
        QDir dir(root);
        if (!dir.exists()) {
            continue;
        }
        for (const QString& entry : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QVersionNumber version = QVersionNumber::fromString(entry);
            const QString candidate = dir.filePath(entry + QStringLiteral("/bin/1cv8.exe"));
            if (version.isNull() || !QFileInfo::exists(candidate)) {
                continue;
            }
            result.push_back(PlatformInstallation{
                version, candidate,
                root.contains(QStringLiteral("(x86)")) ? QStringLiteral("x86")
                                                       : QStringLiteral("x64")});
        }
    }
    std::sort(result.begin(), result.end(), [](const PlatformInstallation& lhs,
                                               const PlatformInstallation& rhs) {
        if (lhs.version != rhs.version) {
            return lhs.version > rhs.version;
        }
        // При равной версии предпочитаем x64, как старый поиск (он обходил
        // C:/Program Files раньше x86).
        return lhs.architecture == QStringLiteral("x64") &&
               rhs.architecture == QStringLiteral("x86");
    });
    return result;
}

/// Путь к 1cv8.exe: переменная V8_1CV8_EXE, иначе самая свежая из обычных
/// установок.  Без явного выбора эта версия используется и для запуска
/// клиентов, и для применения конфигурации.
QString findPlatformExecutable() {
    const QString override = qEnvironmentVariable("V8_1CV8_EXE");
    if (!override.isEmpty() && QFileInfo::exists(override)) {
        return override;
    }
    const std::vector<PlatformInstallation> platforms = installedPlatforms();
    return platforms.empty() ? QString() : platforms.front().executable;
}

/// Выбор версии из меню «Сервис», сохранённый в QSettings.  Пустое значение —
/// автоматический выбор последней установленной версии.
QString rawPlatformPreference() {
    QSettings stored(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                     QStringLiteral("v8designer"));
    // Пустое значение — это осознанный выбор «Автоматически»; отличаем его от
    // отсутствия ключа, иначе портативная настройка вернула бы старую версию.
    if (stored.contains(QStringLiteral("service/platformExecutable"))) {
        return stored.value(QStringLiteral("service/platformExecutable")).toString();
    }
    QSettings portable(QCoreApplication::applicationDirPath() +
                           QStringLiteral("/v8designer.ini"),
                       QSettings::IniFormat);
    return portable.value(QStringLiteral("service/platformExecutable")).toString();
}

void savePlatformPreference(const QString& executable) {
    QSettings stored(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("v8toolkit"),
                     QStringLiteral("v8designer"));
    stored.setValue(QStringLiteral("service/platformExecutable"), executable);
    stored.sync();
    // Портативный файл тоже обновляем: при смене режима хранения настройка не
    // должна «воскресать» старой версией.
    QSettings portable(QCoreApplication::applicationDirPath() +
                           QStringLiteral("/v8designer.ini"),
                       QSettings::IniFormat);
    portable.setValue(QStringLiteral("service/platformExecutable"), executable);
    portable.sync();
}

/// Явно выбранная версия, если её файл ещё существует; иначе автоматическая.
QString selectedPlatformExecutable() {
    const QString saved = rawPlatformPreference();
    if (!saved.isEmpty() && QFileInfo::exists(saved)) {
        return saved;
    }
    return findPlatformExecutable();
}

/// Клиентский исполняемый файл: тонкий клиент лежит рядом с `1cv8.exe`
/// (`1cv8c.exe`), толстый и конфигуратор — это сам `1cv8.exe`.
QString findPlatformClientExecutable(bool thin) {
    if (thin) {
        const QString override = qEnvironmentVariable("V8_1CV8C_EXE");
        if (!override.isEmpty() && QFileInfo::exists(override)) {
            return override;
        }
    }
    const QString base = selectedPlatformExecutable();
    if (!thin || base.isEmpty()) {
        return base;
    }
    const QString candidate =
        QFileInfo(base).absolutePath() + QStringLiteral("/1cv8c.exe");
    return QFileInfo::exists(candidate) ? candidate : QString();
}

} // namespace

void MainWindow::refreshUpdateAvailability() {
    const bool staged = hasStagedConfiguration();
    if (updateDbAction_ != nullptr) {
        updateDbAction_->setEnabled(staged);
    }
}

bool MainWindow::applyStagedConfiguration(QString* error) {
    return updateDatabaseConfiguration(error);
}

bool MainWindow::hasStagedConfiguration() const {
    if (cfPath_.isEmpty()) {
        return false;
    }
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database = v8::storage::Database::open(
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String())), &error);
    if (database == nullptr) {
        return false;
    }
    const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
    if (staged == nullptr) {
        return false;
    }
    for (std::uint32_t record = 0; record < staged->recordCount(); ++record) {
        v8::storage::Record row;
        if (staged->readRecord(record, row, &error) && !row.deleted) {
            return true;
        }
    }
    return false;
}

bool MainWindow::applyDatabaseNatively(QString* error) {
    if (cfPath_.isEmpty()) {
        *error = QStringLiteral("База не открыта.");
        return false;
    }
    std::u16string error16;
    v8::storage::WriteOptions options;
    // `cfPath_` может быть как файлом .1CD, так и каталогом базы: редактор
    // открывает только файл, поэтому путь разрешается так же, как везде.
    const std::filesystem::path databasePath =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(databasePath, options, &error16);
    if (!editor) {
        *error = QString::fromStdU16String(error16);
        return false;
    }
    v8::metadata::ApplyResult result;
    if (!v8::metadata::applyStagedConfiguration(*editor, &result, &error16)) {
        *error = QString::fromStdU16String(error16);
        return false;
    }
    if (!editor->save(&error16)) {
        *error = QString::fromStdU16String(error16);
        return false;
    }
    // 1С кэширует разобранную конфигурацию по пути базы и иначе покажет
    // старое состояние: сбрасываем кэш, пока платформа не запущена.
    v8::metadata::invalidatePlatformCache(databasePath, &error16);
    return true;
}

bool MainWindow::updateDatabaseConfiguration(QString* error) {
    if (cfPath_.isEmpty()) {
        *error = QStringLiteral("База не открыта.");
        return false;
    }
    if (!hasStagedConfiguration()) {
        *error = QStringLiteral("Нет неприменённой конфигурации: применять нечего.");
        return false;
    }
    // 1С не сможет заменить файл, пока его держит наша читалка.
    cfReader_.reset();

    // Сначала пробуем применить конфигурацию сами (ADR-0043): это работает,
    // когда менялись только реквизиты существующих справочников.
    QString nativeError;
    if (applyDatabaseNatively(&nativeError)) {
        reloadConfigurationSilently();
        statusBar()->showMessage(
            QStringLiteral("Конфигурация базы данных обновлена без платформы 1С."), 8000);
        return true;
    }
    // Причину неудачи видно и без отладчика: путь к файлу задаёт переменная,
    // а `V8TOOL_NO_PLATFORM` запрещает запускать 1С (диагностика и тесты).
    if (const QByteArray errorPath = qgetenv("V8TOOL_ERROR_FILE"); !errorPath.isEmpty()) {
        QFile log(QString::fromLocal8Bit(errorPath));
        if (log.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            log.write(nativeError.toUtf8());
        }
    }
    if (qEnvironmentVariableIsSet("V8TOOL_NO_PLATFORM")) {
        reloadConfigurationSilently();
        *error = nativeError;
        return false;
    }
    // Молча запускать 1С нельзя: показываем причину и спрашиваем.
    if (!quietUpdates_ && !nativeError.isEmpty()) {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("Применить без 1С не удалось"),
            QStringLiteral("%1\n\nЗапустить обновление платформой 1С?").arg(nativeError),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (answer != QMessageBox::Yes) {
            reloadConfigurationSilently();
            *error = nativeError;
            return false;
        }
    }

    const QString executable = findPlatformClientExecutable(false);
    if (executable.isEmpty()) {
        reloadConfigurationSilently();
        *error = nativeError.isEmpty()
                     ? QStringLiteral("Не найден 1cv8.exe. Укажите путь в переменной "
                                      "V8_1CV8_EXE — перестроить таблицы может только "
                                      "платформа (ADR-0042).")
                     : nativeError;
        return false;
    }
    QTemporaryDir temporary;
    const QString logPath = temporary.filePath(QStringLiteral("update.log"));
    QProcess process;
    process.setProgram(executable);
    process.setArguments({QStringLiteral("DESIGNER"),
                          QStringLiteral("/F"),
                          QDir(cfPath_).exists() ? cfPath_
                                                 : QFileInfo(cfPath_).absolutePath(),
                          QStringLiteral("/UpdateDBCfg"), QStringLiteral("/Out"), logPath});
    process.start();
    if (!process.waitForStarted(15000)) {
        reloadConfigurationSilently();
        *error = QStringLiteral("Не удалось запустить 1cv8.exe: %1").arg(process.errorString());
        return false;
    }
    if (!process.waitForFinished(300000)) {
        process.kill();
        process.waitForFinished(5000);
        reloadConfigurationSilently();
        *error = QStringLiteral("1cv8.exe не завершил обновление за 5 минут.");
        return false;
    }
    const int code = process.exitCode();
    QString log;
    QFile logFile(logPath);
    if (logFile.open(QIODevice::ReadOnly)) {
        const QByteArray bytes = logFile.readAll();
        if (bytes.size() >= 2) {
            log = QString::fromUtf16(reinterpret_cast<const char16_t*>(bytes.constData() + 2),
                                     static_cast<qsizetype>((bytes.size() - 2) / 2))
                      .trimmed();
        } else {
            log = QString::fromLocal8Bit(bytes).trimmed();
        }
    }
    reloadConfigurationSilently();
    if (code != 0) {
        *error = QStringLiteral("1cv8.exe вернул код %1.%2")
                     .arg(code)
                     .arg(log.isEmpty() ? QString() : QStringLiteral("\n") + log);
        return false;
    }
    appendOutput(QStringLiteral("Конфигурация базы данных обновлена (1cv8.exe, код %1).").arg(code));
    statusBar()->showMessage(QStringLiteral("Конфигурация базы данных обновлена"));
    if (updateDbAction_ != nullptr) {
        updateDbAction_->setEnabled(false);
    }
    return true;
}

void MainWindow::launchPlatform(PlatformLaunch mode) {
    if (cfPath_.isEmpty()) {
        QMessageBox::information(
            this, QStringLiteral("Сервис"),
            QStringLiteral("Сначала откройте файловую базу 1С или создайте новую."));
        return;
    }
    const bool thin = mode == PlatformLaunch::ThinClient;
    const QString executable = findPlatformClientExecutable(thin);
    if (executable.isEmpty()) {
        const QString expected = thin ? QStringLiteral("1cv8c.exe (тонкий клиент)")
                                      : QStringLiteral("1cv8.exe");
        QMessageBox::warning(
            this, QStringLiteral("Сервис"),
            QStringLiteral("Не найден %1. Укажите путь в переменной %2 "
                           "или установите платформу 1С.")
                .arg(expected,
                     thin ? QStringLiteral("V8_1CV8C_EXE") : QStringLiteral("V8_1CV8_EXE")));
        return;
    }
    const std::filesystem::path databaseFile =
        CatalogCreate::databasePath(std::filesystem::path(cfPath_.toStdU16String()));
    if (databaseFile.empty()) {
        QMessageBox::information(
            this, QStringLiteral("Сервис"),
            QStringLiteral("Запуск 1С поддерживается только для файловой базы 1CD."));
        return;
    }
    const QString databasePath = QFileInfo(toQString(databaseFile.u16string())).absolutePath();
    QStringList arguments;
    arguments << (mode == PlatformLaunch::Configurator ? QStringLiteral("DESIGNER")
                                                       : QStringLiteral("ENTERPRISE"));
    arguments << QStringLiteral("/F") << databasePath;
    if (!QProcess::startDetached(executable, arguments, databasePath)) {
        appendOutput(QStringLiteral("Не удалось запустить 1С: %1").arg(executable));
        QMessageBox::warning(this, QStringLiteral("Сервис"),
                             QStringLiteral("Не удалось запустить %1.").arg(executable));
        return;
    }
    const QString title =
        mode == PlatformLaunch::Configurator
            ? QStringLiteral("Конфигуратор 1С")
            : (thin ? QStringLiteral("Тонкий клиент 1С") : QStringLiteral("Толстый клиент 1С"));
    appendOutput(QStringLiteral("Запущен %1: %2").arg(title, executable));
    statusBar()->showMessage(QStringLiteral("Запущен %1").arg(title), 5000);
}

void MainWindow::buildPlatformVersionMenu(QMenu* menu) {
    auto* group = new QActionGroup(menu);
    group->setExclusive(true);
    const std::vector<PlatformInstallation> platforms = installedPlatforms();
    const QString saved = rawPlatformPreference();
    const bool savedExists = !saved.isEmpty() && QFileInfo::exists(saved);
    QString automatic = QStringLiteral("Автоматически (последняя установленная)");
    if (!platforms.empty()) {
        automatic += QStringLiteral(" — %1 (%2)")
                         .arg(platforms.front().version.toString(), platforms.front().architecture);
    }
    QAction* autoAction = menu->addAction(automatic);
    autoAction->setCheckable(true);
    autoAction->setChecked(!savedExists);
    autoAction->setToolTip(QStringLiteral("Выбирать самую свежую установленную версию 1С"));
    bool matchedSaved = false;
    group->addAction(autoAction);
    connect(autoAction, &QAction::triggered, this, [this] {
        savePlatformPreference(QString());
        appendOutput(QStringLiteral("Версия 1С: автоматический выбор последней установленной"));
    });
    menu->addSeparator();
    if (platforms.empty()) {
        QAction* none = menu->addAction(QStringLiteral("Установленные версии не найдены"));
        none->setEnabled(false);
        return;
    }
    for (const PlatformInstallation& platform : platforms) {
        QAction* action = menu->addAction(
            QStringLiteral("%1 (%2)").arg(platform.version.toString(), platform.architecture));
        action->setCheckable(true);
        action->setToolTip(platform.executable);
        const bool checked =
            savedExists &&
            QFileInfo(platform.executable).canonicalFilePath() ==
                QFileInfo(saved).canonicalFilePath();
        action->setChecked(checked);
        matchedSaved = matchedSaved || checked;
        group->addAction(action);
        const QString executable = platform.executable;
        connect(action, &QAction::triggered, this, [this, executable] {
            savePlatformPreference(executable);
            appendOutput(QStringLiteral("Версия 1С для запуска: %1").arg(executable));
        });
    }
    if (!matchedSaved) {
        autoAction->setChecked(true);
    }
}

void MainWindow::appendOutput(const QString& text) {
    output_->appendPlainText(text);
}

void MainWindow::appendConfigurationBootstrapOutput(bool configurationCreated,
                                                    std::size_t cachesReset) {
    if (configurationCreated) {
        appendOutput(QStringLiteral("База была пустой: создана первая конфигурация — "
                                    "«Конфигурация» с языком «Русский»; объект записан уже в неё."));
    }
    if (cachesReset != 0) {
        appendOutput(QStringLiteral("Кэши метаданных PARAMS сброшены (%1): платформа соберёт их "
                                    "заново при следующем изменении структуры базы.")
                         .arg(static_cast<qulonglong>(cachesReset)));
    }
}

void MainWindow::applyAppearance(bool rebuildViews, bool includeGallery) {
    v8::shell::apply();
    BslHighlighter::updatePaletteForAll();

    // Полотно MDI и заголовки подокон рисуются токенами темы: их тоже
    // перерисовываем, иначе после смены оформления остаётся прежний цвет.
    if (tabs_ != nullptr) {
        tabs_->refreshAppearance();
    }
    if (themeStatus_ != nullptr) {
        themeStatus_->setText(v8::shell::themeDescription());
    }
    updateThemeChecks();

    if (rebuildViews) {
        // Контролы формы кешируют палитру и QSS при создании, поэтому смена
        // темы пересобирает превью, а не только перерисовывает его.
        for (QWidget* tab : contentTabs_) {
            if (auto* view = dynamic_cast<FormView*>(tab)) {
                view->refreshAppearance();
            }
        }
        for (FormDesigner* designer : designerTabs_) {
            designer->refreshAppearance();
        }
        if (includeGallery) {
            if (auto* gallery = findChild<v8::formui::ControlGallery*>()) {
                gallery->refreshAppearance();
            }
        }
    }
    if (objectPalette_ != nullptr) {
        objectPalette_->refreshAppearance();
    }

    update();
    v8::shell::applyWindowFrame(this);
}

void MainWindow::toggleAppearance() {
    const auto next = v8::formui::appearance() == v8::formui::Appearance::Dark
                          ? v8::formui::Appearance::Light
                          : v8::formui::Appearance::Dark;
    v8::formui::setAppearance(next);
    v8::formui::saveAppearance(next);
    applyAppearance(true);
}

void MainWindow::chooseFormTheme(const QString& id) {
    if (id == v8::formui::currentTheme().id) {
        updateThemeChecks();
        return;
    }
    if (!v8::formui::setTheme(id)) {
        return;
    }
    v8::formui::saveThemeAsDefault(id);
    applyAppearance(true);
}

void MainWindow::updateThemeChecks() {
    if (darkAction_ != nullptr) {
        darkAction_->setChecked(v8::formui::appearance() == v8::formui::Appearance::Dark);
    }
    for (auto it = themeActions_.cbegin(); it != themeActions_.cend(); ++it) {
        it.value()->setChecked(it.key() == v8::formui::currentTheme().id);
    }
}
