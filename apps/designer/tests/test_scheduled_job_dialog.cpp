#include <QStringList>

#include "scheduled_job_dialog.h"
#include "test_framework.h"

/// Диалог регламентного задания: поля и режимы расписания переживают
/// заполнение и чтение, сложное расписание выбирает режим «не менять».
V8_TEST(scheduled_job_dialog_form_round_trip) {
    ScheduledJobDialog dialog;
    ScheduledJobForm form;
    form.name = QStringLiteral("Задание1");
    form.synonym = QStringLiteral("Задание один");
    form.comment = QStringLiteral("Комментарий");
    form.key = QStringLiteral("Ключ");
    form.description = QStringLiteral("Описание");
    form.method = QStringLiteral("CommonModule.ОбщийМодуль1.Выполнить");
    form.use = false;
    form.predefined = true;
    form.restartCount = 3;
    form.restartInterval = 60;
    form.scheduleMode = 2;
    form.time = QStringLiteral("09:30:00");
    form.weekDays << QStringLiteral("1") << QStringLiteral("5");
    dialog.setValues(form, true, false);

    const ScheduledJobForm result = dialog.form();
    CHECK_EQ(result.name.toStdString(), "Задание1");
    CHECK_EQ(result.synonym.toStdString(), "Задание один");
    CHECK_EQ(result.method.toStdString(), "CommonModule.ОбщийМодуль1.Выполнить");
    CHECK(!result.use);
    CHECK(result.predefined);
    CHECK_EQ(result.restartCount, 3);
    CHECK_EQ(result.restartInterval, 60);
    CHECK_EQ(result.scheduleMode, 2);
    CHECK_EQ(result.time.toStdString(), "09:30:00");
    CHECK_EQ(result.weekDays.size(), 2);

    dialog.setValues(result, true, true);
    CHECK_EQ(dialog.form().scheduleMode, 4);
}
