// UI-путь внешнего объекта: диалог реквизита с типом «Ссылка» и обработчик
// команды в разборе формы.  Оба места появились для полного редактора внешних
// форм (.epf/.erf): раньше тип «Ссылка» у внешнего реквизита убирался из
// списка, а восьмое поле записи команды (`<Action>`) не читалось.

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStringList>

#include "catalog_attribute_dialog.h"
#include "external_object_dialog.h"
#include "form_command_dialog.h"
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
    const QStringList parsed = dialog.referenceGuids();
    CHECK_EQ(parsed.size(), 1);
    if (parsed.size() == 1) {
        CHECK_EQ(parsed.at(0).toStdString(), "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee");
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
