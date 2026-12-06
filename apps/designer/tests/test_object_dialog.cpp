#include "object_dialog.h"
#include "test_framework.h"

/// Диалог объекта общего движка: поля строятся по реестру вида, значения
/// свойств переживают заполнение и чтение, число платформы выбирает то же
/// значение, что и имя (ADR-0103).
V8_TEST(object_dialog_reads_kind_properties) {
    ObjectDialog dialog(QStringLiteral("CommandGroup"));
    ObjectForm form;
    form.name = QStringLiteral("Группа");
    form.synonym = QStringLiteral("Группа синоним");
    form.comment = QStringLiteral("Комментарий");
    form.properties.append({QStringLiteral("CATEGORY"), QStringLiteral("ActionsPanel")});
    form.properties.append({QStringLiteral("REPRESENTATION"), QStringLiteral("Auto")});
    dialog.setValues(form);

    const ObjectForm result = dialog.form();
    CHECK_EQ(result.name.toStdString(), "Группа");
    CHECK_EQ(result.synonym.toStdString(), "Группа синоним");
    CHECK_EQ(result.properties.size(), 2);
    CHECK_EQ(result.properties.at(0).first.toStdString(), "CATEGORY");
    CHECK_EQ(result.properties.at(0).second.toStdString(), "ActionsPanel");
    CHECK_EQ(result.properties.at(1).second.toStdString(), "Auto");

    // Значение из конфигурации приходит числом платформы: «8» — та же
    // командная панель формы, что и FormCommandBar.
    ObjectForm numeric;
    numeric.properties.append({QStringLiteral("CATEGORY"), QStringLiteral("8")});
    dialog.setValues(numeric);
    CHECK_EQ(dialog.form().properties.at(0).second.toStdString(), "FormCommandBar");

    // Свойства по умолчанию — из шаблона вида: «Панель действий» и «Авто».
    ObjectDialog fresh(QStringLiteral("CommandGroup"));
    const ObjectForm defaults = fresh.form();
    CHECK_EQ(defaults.properties.size(), 2);
    CHECK_EQ(defaults.properties.at(0).second.toStdString(), "ActionsPanel");
    CHECK_EQ(defaults.properties.at(1).second.toStdString(), "Auto");

    // Неизвестный вид — диалог без свойств, только общие поля.
    ObjectDialog unknown(QStringLiteral("НетТакогоВида"));
    CHECK(unknown.form().properties.isEmpty());
}

/// Вид без настраиваемых свойств: заголовок диалога берётся из реестра, полей
/// свойств нет, а общие поля заполняются и читаются как обычно (ADR-0103).
V8_TEST(object_dialog_kind_without_properties) {
    ObjectDialog dialog(QStringLiteral("SettingsStorage"));
    CHECK_EQ(dialog.windowTitle().toStdString(), "Хранилище настроек");

    ObjectForm form;
    form.name = QStringLiteral("Хранилище1");
    form.synonym = QStringLiteral("Основное");
    form.comment = QStringLiteral("Комментарий");
    dialog.setValues(form);

    const ObjectForm result = dialog.form();
    CHECK_EQ(result.name.toStdString(), "Хранилище1");
    CHECK_EQ(result.synonym.toStdString(), "Основное");
    CHECK_EQ(result.comment.toStdString(), "Комментарий");
    CHECK(result.properties.isEmpty());

    // Неизвестный вид остаётся с нейтральным заголовком, но с теми же полями.
    ObjectDialog unknown(QStringLiteral("НетТакогоВида"));
    CHECK_EQ(unknown.windowTitle().toStdString(), "Объект метаданных");
}
