// UI-путь внешнего объекта: диалог реквизита с типом «Ссылка» и обработчик
// команды в разборе формы.  Оба места появились для полного редактора внешних
// форм (.epf/.erf): раньше тип «Ссылка» у внешнего реквизита убирался из
// списка, а восьмое поле записи команды (`<Action>`) не читалось.

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QStringList>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItem>

#include <functional>

#include "catalog_attribute_dialog.h"
#include "external_form_tree.h"
#include "external_object_dialog.h"
#include "form_command_dialog.h"
#include "form_view.h"
#include "open_file_texts.h"
#include "template_dialog.h"
#include "test_framework.h"
#include "v8/form/form.h"

namespace {

QComboBox* kindCombo(CatalogAttributeDialog& dialog) {
    // kind_ создаётся раньше target_, поэтому это первый QComboBox диалога.
    const QList<QComboBox*> combos = dialog.findChildren<QComboBox*>();
    return combos.isEmpty() ? nullptr : combos.front();
}

v8::form::Item testField(const char16_t* name) {
    v8::form::Item item;
    item.type = v8::form::ItemType::Field;
    item.name = name;
    item.title = name;
    item.dataPath = std::u16string(u"Объект.") + name;
    return item;
}

/// Форма для меню переносов: обычная группа с двумя полями, вложенная
/// группа страниц со страницей и полем, а также поле верхнего уровня.
v8::form::Form fieldGroupMenuForm() {
    v8::form::Form form;
    form.title = u"Форма";

    v8::form::Item group;
    group.type = v8::form::ItemType::Group;
    group.groupKind = 5;
    group.name = u"Группа1";
    group.title = u"Группа1";
    group.children.push_back(testField(u"Поле1"));
    group.children.push_back(testField(u"Поле2"));

    v8::form::Item pages;
    pages.type = v8::form::ItemType::Group;
    pages.groupKind = 3;
    pages.name = u"Страницы";
    pages.title = u"Страницы";
    v8::form::Item page;
    page.type = v8::form::ItemType::Group;
    page.groupKind = 4;
    page.name = u"Страница1";
    page.title = u"Страница1";
    page.children.push_back(testField(u"ПолеСтраницы"));
    pages.children.push_back(page);
    group.children.push_back(pages);

    form.items.push_back(group);
    form.items.push_back(testField(u"ПолеВерх"));
    return form;
}

QTreeWidget* structureTree(FormView& view) {
    for (QTreeWidget* tree : view.findChildren<QTreeWidget*>()) {
        if (tree->columnCount() == 2 && tree->headerItem() != nullptr &&
            tree->headerItem()->text(0) == QStringLiteral("Элемент") &&
            tree->headerItem()->text(1) == QStringLiteral("Вид")) {
            return tree;
        }
    }
    return nullptr;
}

QTreeWidgetItem* findTreeNode(QTreeWidgetItem* node, const QString& text) {
    if (node == nullptr) {
        return nullptr;
    }
    if (node->text(0) == text) {
        return node;
    }
    for (int index = 0; index < node->childCount(); ++index) {
        if (QTreeWidgetItem* found = findTreeNode(node->child(index), text)) {
            return found;
        }
    }
    return nullptr;
}

QTreeWidgetItem* findTreeNode(QTreeWidget* tree, const QString& text) {
    for (int index = 0; index < tree->topLevelItemCount(); ++index) {
        if (QTreeWidgetItem* found = findTreeNode(tree->topLevelItem(index), text)) {
            return found;
        }
    }
    return nullptr;
}

struct StructureMenuSnapshot {
    bool opened = false;
    QStringList all;
    QStringList enabled;
};

/// Открывает контекстное меню дерева и снимает его пункты.  `trigger`
/// запускает выбранный пункт после закрытия меню — так виджет-тест проходит
/// путь «пункт → обработчик» без модального выбора группы.
StructureMenuSnapshot structureMenu(QTreeWidget* tree, QTreeWidgetItem* node,
                                    const QString& trigger = QString(),
                                    const std::function<void(QInputDialog*)>& choose = {}) {
    StructureMenuSnapshot snapshot;
    tree->setCurrentItem(node);
    node->setSelected(true);
    QTimer chooserTimer;
    if (choose) {
        chooserTimer.setInterval(10);
        QObject::connect(&chooserTimer, &QTimer::timeout, [&] {
            auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
            if (dialog == nullptr) {
                return;
            }
            chooserTimer.stop();
            choose(dialog);
        });
        chooserTimer.start();
    }
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, [&] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr) {
            return;
        }
        snapshot.opened = true;
        QAction* chosen = nullptr;
        for (QAction* action : menu->actions()) {
            if (action->isSeparator()) {
                continue;
            }
            snapshot.all.append(action->text());
            if (action->isEnabled()) {
                snapshot.enabled.append(action->text());
            }
            if (!trigger.isEmpty() && action->text() == trigger && action->isEnabled()) {
                chosen = action;
            }
        }
        menu->close();
        if (chosen != nullptr) {
            chosen->trigger();
        }
    });
    timer.start(0);
    QMetaObject::invokeMethod(tree, "customContextMenuRequested", Qt::DirectConnection,
                              Q_ARG(QPoint, QPoint(-1, -1)));
    timer.stop();
    chooserTimer.stop();
    return snapshot;
}

} // namespace

V8_TEST(external_attribute_dialog_keeps_reference_and_parses_guids) {
    CatalogAttributeDialog dialog;
    dialog.setExternalObjectMode(QStringLiteral("Внешняя обработка"));

    QComboBox* kind = kindCombo(dialog);
    CHECK(kind != nullptr);
    if (kind == nullptr) {
        return;
    }
    // Раньше этот пункт удалялся: теперь ссылочный реквизит задаётся GUID-ами.
    const int reference =
        kind->findData(static_cast<int>(v8::metadata::AttributeKind::Reference));
    CHECK(reference >= 0);
    if (reference < 0) {
        return;
    }
    kind->setCurrentIndex(reference);
    CHECK(dialog.kind() == v8::metadata::AttributeKind::Reference);

    QLineEdit* guids = dialog.findChild<QLineEdit*>(
        QStringLiteral("externalReferenceGuidsEdit"));
    CHECK(guids != nullptr);
    if (guids == nullptr) {
        return;
    }
    // Несколько GUID-ов через запятую/точку с запятой и в скобках: каждый
    // нормализуется к нижнему регистру без скобок, порядок сохраняется.
    guids->setText(QStringLiteral("{0F6E3A7C-1B2D-4C5E-8F90-A1B2C3D4E5F6}; "
                                  "11111111-2222-3333-4444-555555555555"));
    const QStringList parsed = dialog.referenceGuids();
    CHECK_EQ(parsed.size(), 2);
    if (parsed.size() == 2) {
        CHECK_EQ(parsed.at(0).toStdString(), "0f6e3a7c-1b2d-4c5e-8f90-a1b2c3d4e5f6");
        CHECK_EQ(parsed.at(1).toStdString(), "11111111-2222-3333-4444-555555555555");
    }
    // Не-GUID не теряется: accept() обязан показать ошибку, а не молча
    // выбросить строку.
    guids->setText(QStringLiteral("не-guid"));
    const QStringList bad = dialog.referenceGuids();
    CHECK_EQ(bad.size(), 1);
    if (bad.size() == 1) {
        CHECK_EQ(bad.at(0).toStdString(), "не-guid");
    }
}

V8_TEST(external_form_attribute_dialog_keeps_reference) {
    CatalogAttributeDialog dialog;
    dialog.setExternalFormAttributeMode(QStringLiteral("Форма1"));

    QComboBox* kind = kindCombo(dialog);
    CHECK(kind != nullptr);
    if (kind == nullptr) {
        return;
    }
    const int reference =
        kind->findData(static_cast<int>(v8::metadata::AttributeKind::Reference));
    CHECK(reference >= 0);
    if (reference < 0) {
        return;
    }
    kind->setCurrentIndex(reference);
    CHECK(dialog.kind() == v8::metadata::AttributeKind::Reference);
    dialog.setExternalReferenceGuids(QStringList{QStringLiteral(
        "AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE")});
    QLineEdit* guids = dialog.findChild<QLineEdit*>(
        QStringLiteral("externalReferenceGuidsEdit"));
    CHECK(guids != nullptr);
    if (guids != nullptr) {
        CHECK(guids->isVisibleTo(&dialog));
        CHECK(guids->isEnabled());
    }
    const QStringList parsed = dialog.referenceGuids();
    CHECK_EQ(parsed.size(), 1);
    if (parsed.size() == 1) {
        CHECK_EQ(parsed.at(0).toStdString(), "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee");
    }
}

V8_TEST(external_form_attribute_unknown_type_is_locked) {
    CatalogAttributeDialog dialog;
    dialog.setExternalFormAttributeMode(QStringLiteral("Форма1"));
    dialog.setUnknownType(QStringLiteral("Неизвестный тип"),
                          QStringLiteral("{\"Pattern\"}"));

    QComboBox* kind = kindCombo(dialog);
    CHECK(kind != nullptr);
    if (kind == nullptr) {
        return;
    }
    CHECK(!kind->isEnabled());
    CHECK(kind->currentText().contains(QStringLiteral("Неизвестный")));
    QLabel* typeText = dialog.findChild<QLabel*>(
        QStringLiteral("externalFormAttributeTypeText"));
    CHECK(typeText != nullptr);
    if (typeText != nullptr) {
        CHECK(typeText->isVisibleTo(&dialog));
        CHECK(typeText->text().contains(QStringLiteral("Неизвестный тип")));
        CHECK(typeText->text().contains(QStringLiteral("{\"Pattern\"}")));
    }
}

V8_TEST(external_form_attribute_mixed_shows_references_and_notice) {
    CatalogAttributeDialog dialog;
    dialog.setExisting(QStringLiteral("Смешанный"),
                       v8::metadata::AttributeKind::String, 20, 10, 2, QString(), QString());
    dialog.setExternalFormAttributeMode(QStringLiteral("Форма1"));
    dialog.setExternalReferenceGuids(QStringList{QStringLiteral(
        "AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE")});

    QLineEdit* guids = dialog.findChild<QLineEdit*>(
        QStringLiteral("externalReferenceGuidsEdit"));
    CHECK(guids != nullptr);
    if (guids != nullptr) {
        CHECK(guids->isVisibleTo(&dialog));
        CHECK(guids->isEnabled());
    }
    dialog.setExternalFormTypeWarning(
        QStringLiteral("Неучтённые ветви типа сохраняются при смене типа."));
    QLabel* hint = dialog.findChild<QLabel*>(QStringLiteral("contentHint"));
    CHECK(hint != nullptr);
    if (hint != nullptr) {
        CHECK(hint->text().contains(QStringLiteral("сохраняются")));
    }
}

V8_TEST(external_open_file_texts_are_not_1cd_only) {
    // Шаг A1 плана внешних обработок: один пункт открывает 1CD, .cf/.cfe и
    // .epf/.erf.  Подпись меню остаётся нейтральной, а форматы перечислены в
    // заголовке диалога, подсказке и строке состояния, без старой привязки к 1CD.
    const QString action = v8::designer::texts::openFileAction();
    CHECK_EQ(action, QStringLiteral("Открыть файл…"));
    CHECK(!action.contains(QStringLiteral("1CD")));
    CHECK(v8::designer::texts::openFileDialogTitle().contains(QStringLiteral("1CD")));
    for (const QString& suffix : {QStringLiteral(".cf"), QStringLiteral(".cfe"),
                                  QStringLiteral(".epf"), QStringLiteral(".erf")}) {
        CHECK(v8::designer::texts::openFileDialogTitle().contains(suffix));
    }
    for (const QString& text :
         {v8::designer::texts::openFileStatusTip(), v8::designer::texts::openFileHint(),
          v8::designer::texts::openFileStartupStatus()}) {
        CHECK(!text.contains(QStringLiteral("Открыть файл базы 1CD")));
        CHECK(!text.contains(QStringLiteral("файл базы 1CD")));
        CHECK(!text.contains(QStringLiteral("файла базы 1CD")));
    }
    CHECK(v8::designer::texts::openFileHint().contains(
        QStringLiteral("Файл → Открыть файл… (Ctrl+O)")));
    CHECK(v8::designer::texts::openFileHint().contains(QStringLiteral(".epf")));
    CHECK(v8::designer::texts::openFileHint().contains(QStringLiteral(".erf")));
}

V8_TEST(external_open_file_actions_and_filters_are_discoverable) {
    // Общий фильтр начинается со всех форматов: иначе .epf/.erf скрыты
    // стартовым фильтром 1CD.  Отдельные пункты меню дают прямой способ
    // открыть внешнюю обработку или отчёт, не разыскивая их среди баз.
    const QStringList commonGroups =
        v8::designer::texts::openFileFilters().split(QStringLiteral(";;"));
    CHECK(!commonGroups.isEmpty());
    if (!commonGroups.isEmpty()) {
        for (const QString& mask : {QStringLiteral("*.1CD"), QStringLiteral("*.1cd"),
                                    QStringLiteral("*.cf"), QStringLiteral("*.cfe"),
                                    QStringLiteral("*.epf"), QStringLiteral("*.erf")}) {
            CHECK(commonGroups.first().contains(mask));
        }
    }

    const QString externalFilters = v8::designer::texts::openExternalFilters();
    CHECK(externalFilters.section(QStringLiteral(";;"), 0, 0).contains(QStringLiteral("*.epf")));
    CHECK(externalFilters.section(QStringLiteral(";;"), 0, 0).contains(QStringLiteral("*.erf")));
    CHECK_EQ(v8::designer::texts::openExternalAction(false),
             QStringLiteral("Открыть внешнюю обработку…"));
    CHECK_EQ(v8::designer::texts::openExternalAction(true),
             QStringLiteral("Открыть внешний отчёт…"));
    CHECK_EQ(v8::designer::texts::openExternalDialogTitle(false),
             QStringLiteral("Открыть внешнюю обработку"));
    CHECK_EQ(v8::designer::texts::openExternalDialogTitle(true),
             QStringLiteral("Открыть внешний отчёт"));
}

V8_TEST(external_template_dialog_lists_all_kinds_and_no_body) {
    // Шаг A2: во внешнем режиме диалог нового макета предлагает все 7 типов
    // ExternalTemplateKind и флажок «Без тела» для нетабличных макетов;
    // обычный режим сохраняет прежние 4 типа.
    using Kind = v8::metadata::cf::ExternalTemplateKind;
    TemplateDialog dialog;
    QComboBox* type = dialog.findChild<QComboBox*>(QStringLiteral("templateTypeCombo"));
    QCheckBox* noBody = dialog.findChild<QCheckBox*>(QStringLiteral("templateNoBodyCheckBox"));
    CHECK(type != nullptr);
    CHECK(noBody != nullptr);
    if (type == nullptr || noBody == nullptr) {
        return;
    }
    CHECK_EQ(type->count(), 4);
    CHECK(type->findData(QStringLiteral("HTMLDocument")) < 0);
    CHECK(!noBody->isVisibleTo(&dialog));
    CHECK(!dialog.form().noBody);
    CHECK(dialog.form().type == QStringLiteral("SpreadsheetDocument"));

    dialog.setExternalObjectMode();
    CHECK_EQ(type->count(), 7);
    const QStringList expectedTypes = {
        QStringLiteral("SpreadsheetDocument"), QStringLiteral("TextDocument"),
        QStringLiteral("BinaryData"),          QStringLiteral("DataCompositionSchema"),
        QStringLiteral("ActiveDocument"),      QStringLiteral("HTMLDocument"),
        QStringLiteral("GraphicalSchema")};
    for (const QString& expected : expectedTypes) {
        CHECK(type->findData(expected) >= 0);
    }
    CHECK(noBody->isVisibleTo(&dialog));

    struct Mapping {
        const char* type;
        Kind kind;
    };
    const Mapping mappings[] = {
        {"SpreadsheetDocument", Kind::SpreadsheetDocument},
        {"BinaryData", Kind::BinaryData},
        {"ActiveDocument", Kind::ActiveDocument},
        {"HTMLDocument", Kind::HTMLDocument},
        {"TextDocument", Kind::TextDocument},
        {"GraphicalSchema", Kind::GraphicalSchema},
        {"DataCompositionSchema", Kind::DataCompositionSchema},
    };
    for (const Mapping& mapping : mappings) {
        const std::optional<Kind> parsed =
            templateKindFromTypeName(QString::fromLatin1(mapping.type));
        CHECK(parsed.has_value());
        if (parsed.has_value()) {
            CHECK(*parsed == mapping.kind);
        }
    }
    CHECK(!templateKindFromTypeName(QStringLiteral("Unknown")).has_value());

    // Для табличного документа тело всегда создаёт редактор MXL.
    type->setCurrentIndex(type->findData(QStringLiteral("SpreadsheetDocument")));
    CHECK(!noBody->isEnabled());
    noBody->setChecked(true);
    CHECK(!dialog.form().noBody);
    noBody->setChecked(false);

    // Нетабличный тип: файл тела можно не выбирать.
    type->setCurrentIndex(type->findData(QStringLiteral("TextDocument")));
    CHECK(noBody->isEnabled());
    noBody->setChecked(true);
    const TemplateForm form = dialog.form();
    CHECK(form.type == QStringLiteral("TextDocument"));
    CHECK(form.noBody);
    noBody->setChecked(false);
    CHECK(!dialog.form().noBody);

    TemplateForm values;
    values.type = QStringLiteral("GraphicalSchema");
    values.noBody = true;
    dialog.setValues(values);
    CHECK(dialog.form().type == QStringLiteral("GraphicalSchema"));
    CHECK(dialog.form().noBody);
}

V8_TEST(external_template_properties_dialog_collects_fields) {
    // Шаг A3: свойства существующего макета правятся тем же диалогом свойств,
    // что и остальные узлы внешнего объекта: имя (с trim), синоним и
    // многострочный комментарий.  Тело и тип макета этот путь не трогает.
    ExternalObjectDialog dialog(QStringLiteral("макет «Печать»"), QStringLiteral("Печать"),
                                QStringLiteral("Синоним"), QStringLiteral("Комментарий"));
    dialog.setWindowTitle(QStringLiteral("Свойства макета"));
    CHECK_EQ(dialog.windowTitle(), QStringLiteral("Свойства макета"));
    CHECK_EQ(dialog.name(), QStringLiteral("Печать"));
    CHECK_EQ(dialog.synonym(), QStringLiteral("Синоним"));
    CHECK_EQ(dialog.comment(), QStringLiteral("Комментарий"));

    const QList<QLineEdit*> fields = dialog.findChildren<QLineEdit*>();
    CHECK_EQ(fields.size(), 2);
    if (fields.size() == 2) {
        fields[0]->setText(QStringLiteral("  Печать2  "));
        fields[1]->setText(QStringLiteral("  Новый синоним  "));
    }
    QPlainTextEdit* comment = dialog.findChild<QPlainTextEdit*>();
    CHECK(comment != nullptr);
    if (comment != nullptr) {
        comment->setPlainText(QStringLiteral("Первая строка\nВторая строка"));
    }
    CHECK_EQ(dialog.name(), QStringLiteral("Печать2"));
    CHECK_EQ(dialog.synonym(), QStringLiteral("Новый синоним"));
    CHECK_EQ(dialog.comment(), QStringLiteral("Первая строка\nВторая строка"));
}

V8_TEST(form_command_action_is_read_from_xml) {
    const std::u16string xml =
        u"<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\" "
        u"xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">"
        u"<Commands>"
        u"<Command name=\"Команда1\"><Action>ВыполнитьДействие</Action>"
        u"<Shortcut>Ctrl+S</Shortcut><Title><v8:item><v8:lang>ru</v8:lang>"
        u"<v8:content>Команда</v8:content></v8:item></Title></Command>"
        u"<Command name=\"Команда2\"><Title><v8:item><v8:lang>ru</v8:lang>"
        u"<v8:content>Без обработчика</v8:content></v8:item></Title></Command>"
        u"</Commands></Form>";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK_EQ(form.commands.size(), std::size_t{2});
    if (form.commands.size() != 2) {
        return;
    }
    CHECK_EQ(form.commands[0].name, u"Команда1");
    CHECK_EQ(form.commands[0].action, u"ВыполнитьДействие");
    CHECK_EQ(form.commands[0].shortcut, u"Ctrl+S");
    CHECK(form.commands[1].action.empty());
}

V8_TEST(form_command_dialog_creation_mode) {
    FormCommandDialog dialog(FormCommandDialog::Mode::Create);
    CHECK_EQ(dialog.windowTitle(), QStringLiteral("Новая команда"));

    QLineEdit* name = dialog.findChild<QLineEdit*>(QStringLiteral("formCommandName"));
    QLineEdit* synonym =
        dialog.findChild<QLineEdit*>(QStringLiteral("formCommandSynonym"));
    QLineEdit* action = dialog.findChild<QLineEdit*>(QStringLiteral("formCommandAction"));
    CHECK(name != nullptr);
    CHECK(synonym != nullptr);
    CHECK(action != nullptr);
    if (name == nullptr || synonym == nullptr || action == nullptr) {
        return;
    }
    CHECK(name->isEnabled());
    CHECK(!name->isReadOnly());
    name->setText(QStringLiteral("  Выполнить  "));
    synonym->setText(QStringLiteral("Запустить"));
    action->setText(QStringLiteral("  ОбработчикЗапуска  "));
    CHECK_EQ(dialog.commandName(), QStringLiteral("Выполнить"));
    CHECK_EQ(dialog.commandSynonym(), QStringLiteral("Запустить"));
    CHECK_EQ(dialog.commandAction(), QStringLiteral("ОбработчикЗапуска"));

    QDialogButtonBox* buttons = dialog.findChild<QDialogButtonBox*>();
    CHECK(buttons != nullptr);
    if (buttons != nullptr) {
        QPushButton* ok = buttons->button(QDialogButtonBox::Ok);
        CHECK(ok != nullptr);
        if (ok != nullptr) {
            CHECK_EQ(ok->text(), QStringLiteral("Добавить"));
        }
    }

    // The dialog can be accepted with an empty action: the library takes the
    // command name as the default handler.
    action->clear();
    static_cast<QDialog&>(dialog).accept();
    CHECK_EQ(dialog.result(), static_cast<int>(QDialog::Accepted));

    FormCommandDialog edit(QStringLiteral("Команда1"), QStringLiteral("Первая"),
                           QStringLiteral("Действие1"));
    CHECK_EQ(edit.windowTitle(), QStringLiteral("Команда формы"));
    CHECK_EQ(edit.commandName(), QStringLiteral("Команда1"));
    CHECK_EQ(edit.commandSynonym(), QStringLiteral("Первая"));
    CHECK_EQ(edit.commandAction(), QStringLiteral("Действие1"));
}

V8_TEST(external_form_field_group_menu) {
    FormView view;
    view.setExternalEditing(true);
    view.setForm(fieldGroupMenuForm(), QStringLiteral("Форма"),
                 QStringLiteral("Форма1.epf"));
    view.resize(1000, 700);
    view.show();
    QApplication::processEvents();

    QTreeWidget* tree = structureTree(view);
    CHECK(tree != nullptr);
    if (tree == nullptr) {
        view.close();
        return;
    }
    QTreeWidgetItem* groupNode = findTreeNode(tree, QStringLiteral("Группа1"));
    QTreeWidgetItem* firstFieldNode = findTreeNode(tree, QStringLiteral("Поле1"));
    QTreeWidgetItem* secondFieldNode = findTreeNode(tree, QStringLiteral("Поле2"));
    QTreeWidgetItem* pageFieldNode = findTreeNode(tree, QStringLiteral("ПолеСтраницы"));
    QTreeWidgetItem* topFieldNode = findTreeNode(tree, QStringLiteral("ПолеВерх"));
    CHECK(groupNode != nullptr);
    CHECK(firstFieldNode != nullptr);
    CHECK(secondFieldNode != nullptr);
    CHECK(pageFieldNode != nullptr);
    CHECK(topFieldNode != nullptr);
    if (groupNode == nullptr || firstFieldNode == nullptr || secondFieldNode == nullptr ||
        pageFieldNode == nullptr || topFieldNode == nullptr) {
        view.close();
        return;
    }

    // Без обработчиков оболочки пункты есть, но переносы недоступны.
    const StructureMenuSnapshot noHandlers = structureMenu(tree, firstFieldNode);
    CHECK(noHandlers.opened);
    CHECK(noHandlers.all.contains(QStringLiteral("В группу…")));
    CHECK(noHandlers.all.contains(QStringLiteral("Из группы")));
    CHECK(noHandlers.all.contains(QStringLiteral("В группе выше")));
    CHECK(noHandlers.all.contains(QStringLiteral("В группе ниже")));
    CHECK(!noHandlers.enabled.contains(QStringLiteral("В группу…")));
    CHECK(!noHandlers.enabled.contains(QStringLiteral("Из группы")));
    CHECK(!noHandlers.enabled.contains(QStringLiteral("В группе выше")));
    CHECK(!noHandlers.enabled.contains(QStringLiteral("В группе ниже")));

    int toGroupCalls = 0;
    int outCalls = 0;
    int inGroupCalls = 0;
    QString lastField;
    QString lastGroup;
    bool lastUp = false;
    view.setMoveFieldToGroupHandler(
        [&](const QString& field, const QString& group, QString*) {
            ++toGroupCalls;
            lastField = field;
            lastGroup = group;
            return true;
        });
    view.setMoveFieldOutOfGroupHandler(
        [&](const QString& field, const QString& group, QString*) {
            ++outCalls;
            lastField = field;
            lastGroup = group;
            return true;
        });
    view.setMoveFieldInGroupHandler(
        [&](const QString& field, const QString& group, bool up, QString*) {
            ++inGroupCalls;
            lastField = field;
            lastGroup = group;
            lastUp = up;
            return true;
        });

    // У группы переносы полей неприменимы: пункты остаются выключенными.
    const StructureMenuSnapshot groupMenu = structureMenu(tree, groupNode);
    CHECK(groupMenu.opened);
    CHECK(groupMenu.all.contains(QStringLiteral("В группу…")));
    CHECK(!groupMenu.enabled.contains(QStringLiteral("В группу…")));
    CHECK(!groupMenu.enabled.contains(QStringLiteral("Из группы")));
    CHECK(!groupMenu.enabled.contains(QStringLiteral("В группе выше")));
    CHECK(!groupMenu.enabled.contains(QStringLiteral("В группе ниже")));

    // Первое из двух полей группы: в другую группу — можно, вернуть на
    // верхний уровень — можно, в группе выше — край, ниже — есть сосед.
    const StructureMenuSnapshot firstFieldMenu = structureMenu(tree, firstFieldNode);
    CHECK(firstFieldMenu.opened);
    CHECK(firstFieldMenu.enabled.contains(QStringLiteral("В группу…")));
    CHECK(firstFieldMenu.enabled.contains(QStringLiteral("Из группы")));
    CHECK(!firstFieldMenu.enabled.contains(QStringLiteral("В группе выше")));
    CHECK(firstFieldMenu.enabled.contains(QStringLiteral("В группе ниже")));

    // «В группу…» строит список по модели: текущая группа не предлагается,
    // вложенная страница — предлагается, и выбор возвращает её имя.
    QStringList offeredGroups;
    structureMenu(tree, firstFieldNode, QStringLiteral("В группу…"),
                  [&](QInputDialog* dialog) {
                      QComboBox* combo = dialog->findChild<QComboBox*>();
                      if (combo == nullptr) {
                          dialog->reject();
                          return;
                      }
                      for (int index = 0; index < combo->count(); ++index) {
                          const QString text = combo->itemText(index);
                          offeredGroups.append(text);
                          if (text.contains(QStringLiteral("Страница1"))) {
                              combo->setCurrentIndex(index);
                          }
                      }
                      dialog->accept();
                  });
    CHECK_EQ(offeredGroups.size(), 1);
    const QString offeredText = offeredGroups.join(QLatin1Char(' '));
    CHECK(offeredText.contains(QStringLiteral("Страница1")));
    CHECK(offeredText.contains(QStringLiteral("страница")));
    CHECK(!offeredText.contains(QStringLiteral("Группа1")));
    CHECK_EQ(toGroupCalls, 1);
    CHECK_EQ(lastField, QStringLiteral("Поле1"));
    CHECK_EQ(lastGroup, QStringLiteral("Страница1"));

    structureMenu(tree, firstFieldNode, QStringLiteral("В группе ниже"));
    CHECK_EQ(inGroupCalls, 1);
    CHECK_EQ(lastField, QStringLiteral("Поле1"));
    CHECK_EQ(lastGroup, QStringLiteral("Группа1"));
    CHECK(!lastUp);

    const StructureMenuSnapshot secondFieldMenu = structureMenu(tree, secondFieldNode);
    CHECK(secondFieldMenu.enabled.contains(QStringLiteral("В группе выше")));
    CHECK(!secondFieldMenu.enabled.contains(QStringLiteral("В группе ниже")));
    structureMenu(tree, secondFieldNode, QStringLiteral("В группе выше"));
    CHECK_EQ(inGroupCalls, 2);
    CHECK_EQ(lastField, QStringLiteral("Поле2"));
    CHECK_EQ(lastGroup, QStringLiteral("Группа1"));
    CHECK(lastUp);

    structureMenu(tree, firstFieldNode, QStringLiteral("Из группы"));
    CHECK_EQ(outCalls, 1);
    CHECK_EQ(lastField, QStringLiteral("Поле1"));
    CHECK_EQ(lastGroup, QStringLiteral("Группа1"));

    // Поле верхнего уровня можно положить в выбранную группу или страницу,
    // но не вынести «из группы» и не переставить среди полей группы.
    const StructureMenuSnapshot topMenu = structureMenu(tree, topFieldNode);
    CHECK(topMenu.enabled.contains(QStringLiteral("В группу…")));
    CHECK(!topMenu.enabled.contains(QStringLiteral("Из группы")));
    CHECK(!topMenu.enabled.contains(QStringLiteral("В группе выше")));
    CHECK(!topMenu.enabled.contains(QStringLiteral("В группе ниже")));

    // Единственное поле страницы: вернуть можно, переставлять не с чем.
    const StructureMenuSnapshot pageFieldMenu = structureMenu(tree, pageFieldNode);
    CHECK(pageFieldMenu.enabled.contains(QStringLiteral("Из группы")));
    CHECK(!pageFieldMenu.enabled.contains(QStringLiteral("В группе выше")));
    CHECK(!pageFieldMenu.enabled.contains(QStringLiteral("В группе ниже")));
    structureMenu(tree, pageFieldNode, QStringLiteral("Из группы"));
    CHECK_EQ(outCalls, 2);
    CHECK_EQ(lastField, QStringLiteral("ПолеСтраницы"));
    CHECK_EQ(lastGroup, QStringLiteral("Страница1"));

    CHECK_EQ(toGroupCalls, 1);
    view.close();
}

V8_TEST(external_form_binary_item_actions_use_name_handlers) {
    // У формы из .epf у элементов нет XML-атрибута `id`: разбор двоичной
    // формы заполняет только `binaryId`.  Обработчики оболочки адресуют
    // элементы по имени, поэтому пункты меню не должны отсекаться проверкой
    // id ещё до вызова обработчика.
    v8::form::Form form;
    form.title = u"Форма";
    v8::form::Item group;
    group.type = v8::form::ItemType::Group;
    group.groupKind = 5;
    group.name = u"Распаковка";
    group.title = u"Распаковка";
    group.children.push_back(testField(u"СписокФайлов"));
    v8::form::Item button;
    button.type = v8::form::ItemType::Button;
    button.name = u"Разобрать";
    button.title = u"Разобрать";
    group.children.push_back(button);
    form.items.push_back(group);

    FormView view;
    view.setExternalEditing(true);
    int moveCalls = 0;
    QString movedItem;
    int movedOffset = 0;
    view.setMoveItemHandler([&](const QString& item, int offset, QString*) {
        ++moveCalls;
        movedItem = item;
        movedOffset = offset;
        return true;
    });
    int removeCalls = 0;
    QString removedItem;
    view.setRemoveItemHandler([&](const QString& item, QString*) {
        ++removeCalls;
        removedItem = item;
        return true;
    });
    int buttonCalls = 0;
    QString addedName;
    QString addedTitle;
    QString addedContainer;
    view.setAddButtonHandler([&](const FormView::NewButton& request) {
        ++buttonCalls;
        addedName = request.name;
        addedTitle = request.title;
        addedContainer = request.container;
    });
    view.setForm(form, QStringLiteral("Форма"), QStringLiteral("Форма1.epf"));
    view.resize(1000, 700);
    view.show();
    QApplication::processEvents();

    QTreeWidget* tree = structureTree(view);
    CHECK(tree != nullptr);
    if (tree == nullptr) {
        view.close();
        return;
    }
    QTreeWidgetItem* buttonNode = findTreeNode(tree, QStringLiteral("Разобрать"));
    CHECK(buttonNode != nullptr);
    if (buttonNode == nullptr) {
        view.close();
        return;
    }

    const StructureMenuSnapshot itemMenu = structureMenu(tree, buttonNode);
    CHECK(itemMenu.opened);
    CHECK(itemMenu.enabled.contains(QStringLiteral("Переместить вверх")));

    structureMenu(tree, buttonNode, QStringLiteral("Переместить вверх"));
    CHECK_EQ(moveCalls, 1);
    CHECK_EQ(movedItem, QStringLiteral("Разобрать"));
    CHECK_EQ(movedOffset, -1);

    QTimer confirmTimer;
    confirmTimer.setInterval(10);
    QObject::connect(&confirmTimer, &QTimer::timeout, [&] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box == nullptr) {
            return;
        }
        confirmTimer.stop();
        if (QAbstractButton* yes = box->button(QMessageBox::Yes)) {
            yes->click();
        } else {
            box->reject();
        }
    });
    confirmTimer.start();
    structureMenu(tree, buttonNode, QStringLiteral("Удалить"));
    confirmTimer.stop();
    CHECK_EQ(removeCalls, 1);
    CHECK_EQ(removedItem, QStringLiteral("Разобрать"));

    bool sawButtonDialog = false;
    QTimer buttonDialogTimer;
    buttonDialogTimer.setInterval(10);
    QObject::connect(&buttonDialogTimer, &QTimer::timeout, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (dialog == nullptr) {
            return;
        }
        const QList<QLineEdit*> fields = dialog->findChildren<QLineEdit*>();
        if (fields.size() < 2) {
            // Ошибочное информационное окно вместо диалога кнопки не должно
            // оставить тест в модальном цикле.
            dialog->close();
            return;
        }
        buttonDialogTimer.stop();
        sawButtonDialog = true;
        fields[0]->setText(QStringLiteral("НоваяКнопка"));
        fields[1]->setText(QStringLiteral("Новая кнопка"));
        dialog->accept();
    });
    view.selectFormItem(QStringLiteral("Распаковка"));
    buttonDialogTimer.start();
    CHECK(view.addElementOfKind(FormView::ElementKind::Button));
    buttonDialogTimer.stop();
    CHECK(sawButtonDialog);
    CHECK_EQ(buttonCalls, 1);
    CHECK_EQ(addedName, QStringLiteral("НоваяКнопка"));
    CHECK_EQ(addedTitle, QStringLiteral("Новая кнопка"));
    CHECK_EQ(addedContainer, QStringLiteral("Распаковка"));
    view.close();
}

V8_TEST(external_form_default_tree_marker_and_menu) {
    QTreeWidget tree;
    auto* row = new QTreeWidgetItem(&tree);
    row->setText(0, externalFormTreeLabel(QStringLiteral("Форма1"), true));
    CHECK_EQ(row->text(0), QStringLiteral("Форма1 (основная)"));
    row->setText(0, externalFormTreeLabel(QStringLiteral("Форма2"), false));
    CHECK_EQ(row->text(0), QStringLiteral("Форма2"));

    bool triggered = false;
    QMenu menu;
    QAction* action =
        addExternalFormDefaultAction(&menu, false, [&triggered] { triggered = true; });
    CHECK(action != nullptr);
    CHECK(action->isEnabled());
    CHECK_EQ(action->text(), QStringLiteral("Назначить основной"));
    action->trigger();
    CHECK(triggered);

    QMenu defaultMenu;
    QAction* disabled = addExternalFormDefaultAction(&defaultMenu, true, [] {});
    CHECK(disabled != nullptr);
    CHECK(!disabled->isEnabled());
    CHECK_EQ(disabled->toolTip(), QStringLiteral("Форма уже основная"));
}

V8_TEST(external_form_main_attribute_is_marked_and_protected) {
    v8::form::Form form;
    form.title = u"Форма";
    v8::form::Attribute mainAttribute;
    mainAttribute.name = u"Объект";
    mainAttribute.synonym = u"Объект";
    mainAttribute.typeHint = u"Ссылка";
    mainAttribute.isMain = true;
    v8::form::Attribute userAttribute;
    userAttribute.name = u"Заголовок";
    userAttribute.synonym = u"Заголовок";
    userAttribute.typeHint = u"Строка";
    form.attributes.push_back(mainAttribute);
    form.attributes.push_back(userAttribute);

    FormView view;
    view.setExternalEditing(true);
    view.setForm(form, QStringLiteral("Форма"), QStringLiteral("Форма.epf"));
    view.setRemoveAttributeHandler(
        [](const QString&, QString*) { return true; });
    auto* table = view.findChild<QTreeWidget*>(QStringLiteral("formAttributesTable"));
    auto* removeButton =
        view.findChild<QPushButton*>(QStringLiteral("removeFormAttributeButton"));
    CHECK(table != nullptr);
    CHECK(removeButton != nullptr);
    if (table == nullptr || removeButton == nullptr) {
        return;
    }
    CHECK_EQ(table->topLevelItemCount(), 2);
    CHECK_EQ(table->topLevelItem(0)->text(0), QStringLiteral("Объект (главный)"));
    CHECK_EQ(table->topLevelItem(0)->data(0, Qt::UserRole).toString(),
             QStringLiteral("Объект"));
    CHECK(table->topLevelItem(0)->data(0, Qt::UserRole + 1).toBool());
    CHECK_EQ(table->topLevelItem(1)->text(0), QStringLiteral("Заголовок"));
    CHECK(!table->topLevelItem(1)->data(0, Qt::UserRole + 1).toBool());

    table->setCurrentItem(table->topLevelItem(0));
    CHECK(!removeButton->isEnabled());
    table->setCurrentItem(table->topLevelItem(1));
    CHECK(removeButton->isEnabled());
    view.close();
}

V8_TEST(form_view_attribute_columns_show_usage_and_use_always) {
    v8::form::Form form;
    form.title = u"Форма";
    v8::form::Attribute mainAttribute;
    mainAttribute.name = u"Объект";
    mainAttribute.isMain = true;
    mainAttribute.typeHint = u"Ссылка";
    v8::form::Attribute tableAttribute;
    tableAttribute.name = u"ТаблицаИтогов";
    tableAttribute.synonym = u"Таблица итогов";
    tableAttribute.typeHint = u"Таблица значений";
    v8::form::Attribute codeColumn;
    codeColumn.id = 1;
    codeColumn.name = u"Код";
    codeColumn.typeHint = u"Строка";
    v8::form::Attribute sumColumn;
    sumColumn.id = 2;
    sumColumn.name = u"Сумма";
    sumColumn.typeHint = u"Число";
    v8::form::Attribute commentColumn;
    commentColumn.id = 3;
    commentColumn.name = u"Комментарий";
    commentColumn.typeHint = u"Строка";
    tableAttribute.columns = {codeColumn, sumColumn, commentColumn};
    tableAttribute.useAlwaysFields = {u"ТаблицаИтогов.Сумма"};
    v8::form::Attribute titleAttribute;
    titleAttribute.name = u"Заголовок";
    titleAttribute.typeHint = u"Строка";
    form.attributes = {mainAttribute, tableAttribute, titleAttribute};

    v8::form::Item titleField;
    titleField.type = v8::form::ItemType::Field;
    titleField.name = u"ПолеЗаголовка";
    titleField.dataPath = u"Заголовок";
    v8::form::Item table;
    table.type = v8::form::ItemType::Table;
    table.name = u"ТаблицаИтогов";
    table.dataPath = u"ТаблицаИтогов";
    v8::form::Item sumField;
    sumField.type = v8::form::ItemType::Field;
    sumField.name = u"ТаблицаИтоговСумма";
    sumField.dataPath = u"ТаблицаИтогов.Сумма";
    table.children = {sumField};
    form.items = {titleField, table};

    FormView view;
    view.setExternalEditing(true);
    view.setForm(form, QStringLiteral("Форма"), QStringLiteral("Таблица.epf"));
    QStringList requested;
    view.setUseAlwaysHandler(
        [&requested](const QString& attribute, const QString& column, bool useAlways,
                     QString*) {
            requested.append(attribute + QLatin1Char('.') + column + QLatin1Char(':') +
                             (useAlways ? QStringLiteral("on") : QStringLiteral("off")));
            return true;
        });
    auto* attributes = view.findChild<QTreeWidget*>(QStringLiteral("formAttributesTable"));
    CHECK(attributes != nullptr);
    if (attributes == nullptr) {
        view.close();
        return;
    }
    CHECK_EQ(attributes->columnCount(), 5);
    CHECK_EQ(attributes->headerItem()->text(0), QStringLiteral("Реквизит"));
    CHECK_EQ(attributes->headerItem()->text(2), QStringLiteral("На форме"));
    CHECK_EQ(attributes->headerItem()->text(3), QStringLiteral("Использовать всегда"));
    CHECK_EQ(attributes->topLevelItemCount(), 3);

    auto* tableItem = attributes->topLevelItem(1);
    CHECK(tableItem != nullptr);
    if (tableItem == nullptr) {
        view.close();
        return;
    }
    CHECK_EQ(tableItem->text(0), QStringLiteral("ТаблицаИтогов"));
    CHECK_EQ(tableItem->text(2), QStringLiteral("●"));
    CHECK_EQ(tableItem->childCount(), 3);
    CHECK(!tableItem->isExpanded());
    tableItem->setExpanded(true);
    QApplication::processEvents();

    QTreeWidgetItem* codeItem = tableItem->child(0);
    QTreeWidgetItem* sumItem = tableItem->child(1);
    QTreeWidgetItem* commentItem = tableItem->child(2);
    CHECK(codeItem != nullptr && sumItem != nullptr && commentItem != nullptr);
    if (codeItem == nullptr || sumItem == nullptr || commentItem == nullptr) {
        view.close();
        return;
    }
    CHECK_EQ(codeItem->text(0), QStringLiteral("Код"));
    CHECK_EQ(codeItem->text(1), QString());
    CHECK_EQ(codeItem->text(2), QString());
    CHECK(codeItem->checkState(3) == Qt::Unchecked);
    CHECK_EQ(sumItem->text(2), QStringLiteral("●"));
    CHECK(sumItem->checkState(3) == Qt::Checked);
    CHECK(sumItem->toolTip(3).contains(QStringLiteral("ТаблицаИтогов.Сумма")));
    CHECK(commentItem->checkState(3) == Qt::Unchecked);
    CHECK_EQ(attributes->topLevelItem(2)->text(2), QStringLiteral("●"));
    CHECK((sumItem->flags() & Qt::ItemIsUserCheckable) != 0);

    sumItem->setCheckState(3, Qt::Unchecked);
    QCoreApplication::processEvents();
    CHECK_EQ(requested.size(), 1);
    if (!requested.isEmpty()) {
        CHECK_EQ(requested.first(), QStringLiteral("ТаблицаИтогов.Сумма:off"));
    }

    // Без обработчика галочки показываются, но не переключаются; раскрытие
    // реквизита переживает пересборку таблицы.
    view.setUseAlwaysHandler({});
    tableItem = attributes->topLevelItem(1);
    CHECK(tableItem != nullptr && tableItem->isExpanded());
    if (tableItem != nullptr && tableItem->childCount() == 3) {
        CHECK((tableItem->child(1)->flags() & Qt::ItemIsUserCheckable) == 0);
        CHECK(tableItem->child(1)->checkState(3) == Qt::Checked);
    }
    view.close();
}

V8_TEST(form_view_workbench_layout_and_xml_tab) {
    v8::form::Form form;
    form.title = u"Форма";
    v8::form::Attribute attribute;
    attribute.name = u"Заголовок";
    attribute.synonym = u"Заголовок";
    attribute.typeHint = u"Строка";
    form.attributes.push_back(attribute);

    QTemporaryDir directory;
    CHECK(directory.isValid());
    const QString path = directory.path() + QStringLiteral("/Form.xml");
    const QByteArray source = QByteArrayLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Form>сырой текст</Form>\n");
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    CHECK_EQ(file.write(source), static_cast<qint64>(source.size()));
    file.close();

    FormView view;
    view.setExternalEditing(true);
    view.setForm(form, QStringLiteral("Форма"), path);
    view.resize(1100, 800);
    view.show();
    QApplication::processEvents();

    auto* tabs = view.findChild<QTabWidget*>(QStringLiteral("formMainTabs"));
    auto* dataTabs = view.findChild<QTabWidget*>(QStringLiteral("formDataTabs"));
    auto* attributes = view.findChild<QTreeWidget*>(QStringLiteral("formAttributesTable"));
    auto* preview = view.findChild<QScrollArea*>(QStringLiteral("formPreviewArea"));
    auto* xml = view.findChild<QPlainTextEdit*>(QStringLiteral("formXmlView"));
    CHECK(tabs != nullptr);
    CHECK(dataTabs != nullptr);
    CHECK(attributes != nullptr);
    CHECK(preview != nullptr);
    CHECK(xml != nullptr);
    if (tabs == nullptr || dataTabs == nullptr || attributes == nullptr ||
        preview == nullptr || xml == nullptr) {
        view.close();
        return;
    }

    // Основные вкладки повторяют Nexo BSL/1C: форма, модуль и исходный XML.
    CHECK_EQ(tabs->count(), 3);
    CHECK_EQ(tabs->tabText(0), QStringLiteral("Форма"));
    CHECK_EQ(tabs->tabText(1), QStringLiteral("Модуль"));
    CHECK_EQ(tabs->tabText(2), QStringLiteral("XML"));
    CHECK_EQ(dataTabs->count(), 2);
    CHECK_EQ(dataTabs->tabText(0), QStringLiteral("Реквизиты (1)"));
    CHECK_EQ(dataTabs->tabText(1), QStringLiteral("Команды (0)"));

    // На экране «Форма» одновременно видны реквизиты и предпросмотр.
    view.showFormTab();
    QApplication::processEvents();
    CHECK_EQ(tabs->currentIndex(), 0);
    CHECK(attributes->isVisible());
    CHECK(preview->isVisible());
    CHECK(view.isAncestorOf(view.structurePanel()));
    CHECK(view.structurePanel()->isVisible());
    // Форма подстраивается под окно конструктора: жёсткий минимум 620 px
    // заставлял прокручивать её целиком даже при свободной высоте.
    CHECK_EQ(preview->widget()->minimumHeight(), 0);

    view.showCommandsTab();
    CHECK_EQ(tabs->currentIndex(), 0);
    CHECK_EQ(dataTabs->currentIndex(), 1);
    view.showAttributesTab();
    CHECK_EQ(tabs->currentIndex(), 0);
    CHECK_EQ(dataTabs->currentIndex(), 0);

    view.showXmlTab();
    CHECK_EQ(tabs->currentIndex(), 2);
    CHECK_EQ(xml->toPlainText(), QString::fromUtf8(source));
    CHECK(xml->isReadOnly());

    // Для двоичного источника вкладка остаётся на месте, но честно объясняет,
    // что исходного Form.xml у контейнера .epf/.erf нет.
    view.setForm(form, QStringLiteral("Форма"), QStringLiteral("Форма.epf"));
    view.showXmlTab();
    CHECK(xml->toPlainText().contains(QStringLiteral("двоичном")));
    CHECK(xml->toPlainText().contains(QStringLiteral("Form.xml")));
    view.close();
}

V8_TEST(form_view_radio_caption_and_auto_max_width_input_are_visible) {
    // Форма YellowPacker: у полей ввода `AutoMaxWidth=false` без ширины.
    // Это не нулевая ширина (скрывать по ней можно только поле-надпись), а
    // обычное поле ввода.  У переключателя заголовок должен выводиться,
    // иначе на экране остаются безымянные «Клиенте / Сервере».
    v8::form::Form form;
    form.title = u"Форма";

    v8::form::Item input = testField(u"Путь");
    input.fieldKind = v8::form::FieldKind::Input;
    input.hasAutoMaxWidth = true;
    input.autoMaxWidth = false;
    input.valueKind = v8::form::ValueKind::String;
    form.items.push_back(input);

    v8::form::Item radio = testField(u"Режим");
    radio.fieldKind = v8::form::FieldKind::RadioButton;
    radio.titleLocation = v8::form::TitleLocation::Left;
    radio.choiceItems = {u"Первый", u"Второй"};
    form.items.push_back(radio);

    FormView view;
    view.setExternalEditing(true);
    view.setForm(form, QStringLiteral("Форма"), QStringLiteral("Форма.epf"));
    view.resize(1000, 700);
    view.show();
    QApplication::processEvents();

    auto* preview = view.findChild<QScrollArea*>(QStringLiteral("formPreviewArea"));
    CHECK(preview != nullptr);
    if (preview == nullptr || preview->widget() == nullptr) {
        view.close();
        return;
    }
    bool inputVisible = false;
    for (QLineEdit* edit : preview->widget()->findChildren<QLineEdit*>()) {
        if (edit->isVisible()) {
            inputVisible = true;
            break;
        }
    }
    CHECK(inputVisible);
    bool radioCaptionVisible = false;
    for (QLabel* label : preview->widget()->findChildren<QLabel*>()) {
        if (label->isVisible() && label->text() == QStringLiteral("Режим:")) {
            radioCaptionVisible = true;
            break;
        }
    }
    CHECK(radioCaptionVisible);
    view.close();
}

V8_TEST(form_view_element_picker_dispatches_by_kind) {
    v8::form::Form form = fieldGroupMenuForm();
    FormView view;
    view.setExternalEditing(true);
    QString addedFieldGroup;
    int groupCalls = 0;
    view.setAddFieldHandler([&](const QString& group) { addedFieldGroup = group; });
    view.setAddGroupHandler([&](const QString&) { ++groupCalls; });
    view.setAddButtonHandler([&](const FormView::NewButton&) {});
    view.setAddDecorationHandler([&](const FormView::NewDecoration&) {});
    view.setAddPagesHandler([&](const FormView::NewPages&) {});
    view.setAddPageHandler([&](const FormView::NewPage&) {});
    view.setForm(form, QStringLiteral("Форма"), QStringLiteral("Форма1.epf"));
    view.resize(1000, 700);
    view.show();
    QApplication::processEvents();

    auto* button = view.findChild<QPushButton*>(QStringLiteral("formAddElementButton"));
    QTreeWidget* tree = structureTree(view);
    CHECK(button != nullptr);
    CHECK(tree != nullptr);
    if (button == nullptr || tree == nullptr) {
        view.close();
        return;
    }
    CHECK(button->isVisible());
    CHECK(button->isEnabled());

    // Без выбранного контейнера поле/группу/кнопку добавить некуда, но надпись
    // и страницы пишутся в корень формы и остаются доступными.
    const QList<FormView::ElementKind> before = view.availableElementKinds();
    CHECK(!before.contains(FormView::ElementKind::Field));
    CHECK(!before.contains(FormView::ElementKind::UsualGroup));
    CHECK(before.contains(FormView::ElementKind::Decoration));
    CHECK(before.contains(FormView::ElementKind::Pages));

    QTreeWidgetItem* groupNode = findTreeNode(tree, QStringLiteral("Группа1"));
    CHECK(groupNode != nullptr);
    if (groupNode == nullptr) {
        view.close();
        return;
    }
    const StructureMenuSnapshot menu = structureMenu(tree, groupNode);
    CHECK(menu.all.contains(QStringLiteral("Добавить элемент…")));

    view.selectFormItem(QStringLiteral("Группа1"));
    const QList<FormView::ElementKind> available = view.availableElementKinds();
    CHECK(available.contains(FormView::ElementKind::Field));
    CHECK(available.contains(FormView::ElementKind::UsualGroup));
    CHECK(available.contains(FormView::ElementKind::Button));
    CHECK(!available.contains(FormView::ElementKind::Page));

    // Страница доступна только в группе страниц.
    view.selectFormItem(QStringLiteral("Страницы"));
    CHECK(view.availableElementKinds().contains(FormView::ElementKind::Page));

    view.selectFormItem(QStringLiteral("Группа1"));
    bool sawPicker = false;
    QTimer pickerTimer;
    pickerTimer.setInterval(10);
    QObject::connect(&pickerTimer, &QTimer::timeout, [&] {
        QDialog* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (dialog == nullptr ||
            dialog->objectName() != QStringLiteral("formElementPickerDialog")) {
            return;
        }
        auto* list = dialog->findChild<QListWidget*>(QStringLiteral("formElementPickerList"));
        if (list == nullptr) {
            dialog->close();
            return;
        }
        sawPicker = true;
        for (int row = 0; row < list->count(); ++row) {
            if (list->item(row)->text().startsWith(QStringLiteral("Поле ввода"))) {
                list->setCurrentRow(row);
                dialog->accept();
                break;
            }
        }
    });
    pickerTimer.start();
    view.openAddElementPicker();
    pickerTimer.stop();
    CHECK(sawPicker);
    CHECK_EQ(addedFieldGroup, QStringLiteral("Группа1"));
    CHECK_EQ(groupCalls, 0);

    // Прямой путь без диалога использует тот же список видов.
    CHECK(view.addElementOfKind(FormView::ElementKind::UsualGroup));
    CHECK_EQ(groupCalls, 1);
    CHECK(!view.addElementOfKind(FormView::ElementKind::Page));
    view.close();
}

V8_TEST(form_view_tree_drag_moves_fields) {
    v8::form::Form form = fieldGroupMenuForm();
    FormView view;
    view.setExternalEditing(true);
    int toGroupCalls = 0;
    int outCalls = 0;
    int inGroupCalls = 0;
    QString lastField;
    QString lastGroup;
    bool lastUp = false;
    view.setMoveFieldToGroupHandler(
        [&](const QString& field, const QString& group, QString*) {
            ++toGroupCalls;
            lastField = field;
            lastGroup = group;
            return true;
        });
    view.setMoveFieldOutOfGroupHandler(
        [&](const QString& field, const QString& group, QString*) {
            ++outCalls;
            lastField = field;
            lastGroup = group;
            return true;
        });
    view.setMoveFieldInGroupHandler(
        [&](const QString& field, const QString& group, bool up, QString*) {
            ++inGroupCalls;
            lastField = field;
            lastGroup = group;
            lastUp = up;
            return true;
        });
    view.setForm(form, QStringLiteral("Форма"), QStringLiteral("Форма1.epf"));
    view.resize(1000, 700);
    view.show();
    QApplication::processEvents();

    QTreeWidget* tree = structureTree(view);
    CHECK(tree != nullptr);
    if (tree == nullptr) {
        view.close();
        return;
    }
    QTreeWidgetItem* groupNode = findTreeNode(tree, QStringLiteral("Группа1"));
    QTreeWidgetItem* pageNode = findTreeNode(tree, QStringLiteral("Страница1"));
    QTreeWidgetItem* field1Node = findTreeNode(tree, QStringLiteral("Поле1"));
    QTreeWidgetItem* field2Node = findTreeNode(tree, QStringLiteral("Поле2"));
    CHECK(groupNode != nullptr);
    CHECK(pageNode != nullptr);
    CHECK(field1Node != nullptr);
    CHECK(field2Node != nullptr);
    if (groupNode == nullptr || pageNode == nullptr || field1Node == nullptr ||
        field2Node == nullptr) {
        view.close();
        return;
    }
    tree->expandAll();
    QApplication::processEvents();

    auto dropOn = [&](QTreeWidgetItem* target, const QByteArray& field) {
        const QPoint position = tree->visualItemRect(target).center();
        QMimeData mime;
        mime.setData(QStringLiteral("application/x-v8-form-item"), field);
        QDragEnterEvent enter(position, Qt::MoveAction, &mime, Qt::LeftButton,
                              Qt::NoModifier);
        QApplication::sendEvent(tree->viewport(), &enter);
        CHECK(enter.isAccepted());
        QDropEvent drop(QPointF(position), Qt::MoveAction, &mime, Qt::LeftButton,
                        Qt::NoModifier);
        QApplication::sendEvent(tree->viewport(), &drop);
        CHECK(drop.isAccepted());
        QApplication::processEvents();
        QApplication::processEvents();
    };

    // На страницу — поле переносится в выбранный контейнер.
    dropOn(pageNode, QByteArrayLiteral("Поле1"));
    CHECK_EQ(toGroupCalls, 1);
    CHECK_EQ(lastField, QStringLiteral("Поле1"));
    CHECK_EQ(lastGroup, QStringLiteral("Страница1"));

    // На соседнее поле своей группы — меняет порядок в группе.
    dropOn(field2Node, QByteArrayLiteral("Поле1"));
    CHECK_EQ(inGroupCalls, 1);
    CHECK_EQ(lastField, QStringLiteral("Поле1"));
    CHECK_EQ(lastGroup, QStringLiteral("Группа1"));
    CHECK(!lastUp);

    // На строку «Форма» — возврат на верхний уровень.
    dropOn(tree->topLevelItem(0), QByteArrayLiteral("Поле1"));
    CHECK_EQ(outCalls, 1);
    CHECK_EQ(lastField, QStringLiteral("Поле1"));
    CHECK_EQ(lastGroup, QStringLiteral("Группа1"));

    // Падение на собственную группу — не операция: писатель не вызывается.
    const int before = toGroupCalls + outCalls + inGroupCalls;
    const QPoint ownPosition = tree->visualItemRect(groupNode).center();
    QMimeData ownMime;
    ownMime.setData(QStringLiteral("application/x-v8-form-item"), QByteArrayLiteral("Поле1"));
    QDragEnterEvent ownEnter(ownPosition, Qt::MoveAction, &ownMime, Qt::LeftButton,
                             Qt::NoModifier);
    QApplication::sendEvent(tree->viewport(), &ownEnter);
    CHECK(ownEnter.isAccepted());
    QDropEvent ownDrop(QPointF(ownPosition), Qt::MoveAction, &ownMime, Qt::LeftButton,
                       Qt::NoModifier);
    QApplication::sendEvent(tree->viewport(), &ownDrop);
    QApplication::processEvents();
    QApplication::processEvents();
    CHECK(!ownDrop.isAccepted());
    CHECK_EQ(toGroupCalls + outCalls + inGroupCalls, before);
    view.close();
}

V8_TEST(form_view_xml_edit_undo_redo_round_trip) {
    QTemporaryDir directory;
    CHECK(directory.isValid());
    const QString path = directory.path() + QStringLiteral("/Form.xml");
    const QByteArray original =
        QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                          "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\" "
                          "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
                          "  <ChildItems>\n"
                          "    <UsualGroup name=\"Группа\" id=\"3\"><ChildItems/></UsualGroup>\n"
                          "  </ChildItems>\n"
                          "</Form>\n");
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    CHECK_EQ(file.write(original), static_cast<qint64>(original.size()));
    file.close();

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(QString::fromUtf8(original).toStdU16String(), &form, &error));
    FormView view;
    view.setForm(form, QStringLiteral("Форма"), path);
    view.selectFormItem(QStringLiteral("Группа"));

    CHECK(!view.canUndo());
    CHECK(!view.canRedo());
    CHECK(!view.undo());
    view.applyExternalInspectorProperty(QStringLiteral("title"),
                                        QStringLiteral("Новая группа"));
    CHECK(view.saveExternalInspector());

    QByteArray saved;
    CHECK(file.open(QIODevice::ReadOnly));
    saved = file.readAll();
    file.close();
    CHECK(saved != original);
    CHECK(saved.contains("Новая группа"));
    CHECK(view.canUndo());
    CHECK(!view.canRedo());

    CHECK(view.undo());
    CHECK(view.historyError().isEmpty());
    CHECK(file.open(QIODevice::ReadOnly));
    const QByteArray restored = file.readAll();
    file.close();
    CHECK_EQ(restored, original);
    CHECK(!view.canUndo());
    CHECK(view.canRedo());

    CHECK(view.redo());
    CHECK(file.open(QIODevice::ReadOnly));
    const QByteArray redone = file.readAll();
    file.close();
    CHECK_EQ(redone, saved);
    CHECK(view.canUndo());
    CHECK(!view.canRedo());
}

V8_TEST(form_view_history_handlers_bridge_external_source) {
    v8::form::Form form = fieldGroupMenuForm();
    FormView view;
    view.setExternalEditing(true);
    QByteArray source = QByteArrayLiteral("initial");
    view.setHistoryHandlers(
        [&](QByteArray* bytes, QString*) {
            *bytes = source;
            return true;
        },
        [&](const QByteArray& bytes, QString*) {
            source = bytes;
            return true;
        });
    view.setAddFieldHandler([&](const QString& group) {
        source += "|field:" + group.toUtf8();
    });
    view.setForm(form, QStringLiteral("Форма"), QStringLiteral("history.epf"));
    view.selectFormItem(QStringLiteral("Группа1"));
    CHECK(!view.canUndo());
    CHECK(view.addElementOfKind(FormView::ElementKind::Field));
    const QByteArray edited = source;
    CHECK(edited != QByteArrayLiteral("initial"));
    CHECK(view.canUndo());
    CHECK(!view.canRedo());

    CHECK(view.undo());
    CHECK_EQ(source, QByteArrayLiteral("initial"));
    CHECK(view.canRedo());
    CHECK(!view.canUndo());

    CHECK(view.redo());
    CHECK_EQ(source, edited);
    CHECK(view.canUndo());
    CHECK(!view.canRedo());
}
