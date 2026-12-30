// UI-путь внешнего объекта: диалог реквизита с типом «Ссылка» и обработчик
// команды в разборе формы.  Оба места появились для полного редактора внешних
// форм (.epf/.erf): раньше тип «Ссылка» у внешнего реквизита убирался из
// списка, а восьмое поле записи команды (`<Action>`) не читалось.

#include <QComboBox>
#include <QLineEdit>

#include "catalog_attribute_dialog.h"
#include "open_file_texts.h"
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
