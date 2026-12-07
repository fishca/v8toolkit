#include "scheduled_job_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QTime>
#include <QTimeEdit>
#include <QVBoxLayout>

#include "shell/chrome.h"

ScheduledJobDialog::ScheduledJobDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Регламентное задание"));
    setModal(true);
    auto* layout = new QVBoxLayout(this);
    fields_ = new QFormLayout();
    name_ = new QLineEdit(this);
    synonym_ = new QLineEdit(this);
    comment_ = new QLineEdit(this);
    method_ = new QLineEdit(this);
    method_->setPlaceholderText(QStringLiteral("CommonModule.ОбщийМодуль1.Выполнить"));
    key_ = new QLineEdit(this);
    description_ = new QLineEdit(this);
    use_ = new QCheckBox(QStringLiteral("Использование"), this);
    predefined_ = new QCheckBox(QStringLiteral("Предопределённое"), this);
    restartCount_ = new QSpinBox(this);
    restartCount_->setRange(0, 9999);
    restartInterval_ = new QSpinBox(this);
    restartInterval_->setRange(0, 86400);
    restartInterval_->setSuffix(QStringLiteral(" с"));

    fields_->addRow(QStringLiteral("Имя:"), name_);
    fields_->addRow(QStringLiteral("Синоним:"), synonym_);
    fields_->addRow(QStringLiteral("Комментарий:"), comment_);
    fields_->addRow(QStringLiteral("Метод:"), method_);
    fields_->addRow(QStringLiteral("Ключ:"), key_);
    fields_->addRow(QStringLiteral("Описание:"), description_);
    fields_->addRow(QString(), use_);
    fields_->addRow(QString(), predefined_);
    fields_->addRow(QStringLiteral("Повторов при сбое:"), restartCount_);
    fields_->addRow(QStringLiteral("Интервал повтора:"), restartInterval_);
    layout->addLayout(fields_);

    auto* schedule = new QGroupBox(QStringLiteral("Расписание"), this);
    scheduleFields_ = new QFormLayout(schedule);
    scheduleMode_ = new QComboBox(schedule);
    scheduleMode_->addItem(QStringLiteral("Каждые N секунд"));
    scheduleMode_->addItem(QStringLiteral("Ежедневно в"));
    scheduleMode_->addItem(QStringLiteral("По дням недели"));
    scheduleMode_->addItem(QStringLiteral("Ежемесячно"));
    repeatSeconds_ = new QSpinBox(schedule);
    repeatSeconds_->setRange(0, 86400);
    repeatSeconds_->setSuffix(QStringLiteral(" с"));
    time_ = new QTimeEdit(schedule);
    time_->setDisplayFormat(QStringLiteral("HH:mm:ss"));
    weekDaysWidget_ = new QWidget(schedule);
    auto* weekDaysLayout = new QHBoxLayout(weekDaysWidget_);
    weekDaysLayout->setContentsMargins(0, 0, 0, 0);
    static const char* const dayNames[] = {"Пн", "Вт", "Ср", "Чт", "Пт", "Сб", "Вс"};
    for (int day = 0; day < 7; ++day) {
        weekDays_[day] = new QCheckBox(QString::fromUtf8(dayNames[day]), weekDaysWidget_);
        weekDaysLayout->addWidget(weekDays_[day]);
    }
    weekDaysLayout->addStretch();
    dayOfMonth_ = new QSpinBox(schedule);
    dayOfMonth_->setRange(1, 31);
    scheduleFields_->addRow(QStringLiteral("Режим:"), scheduleMode_);
    scheduleFields_->addRow(QStringLiteral("Повтор:"), repeatSeconds_);
    scheduleFields_->addRow(QStringLiteral("Время:"), time_);
    scheduleFields_->addRow(QStringLiteral("Дни недели:"), weekDaysWidget_);
    scheduleFields_->addRow(QStringLiteral("День месяца:"), dayOfMonth_);
    layout->addWidget(schedule);

    auto* hint = v8::shell::hintLabel(
        QStringLiteral("Метод — процедура существующего общего модуля, например "
                       "CommonModule.ОбщийМодуль1.Выполнить. Для сложного расписания "
                       "(несколько дней, месяцы, недели месяца) выберите «Не менять»: "
                       "оно сохранится как есть, а остальные свойства обновятся."),
        this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    connect(scheduleMode_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { updateScheduleRows(); });
    updateScheduleRows();
}

void ScheduledJobDialog::setValues(const ScheduledJobForm& form, bool allowKeepSchedule,
                                   bool advancedSchedule) {
    name_->setText(form.name);
    synonym_->setText(form.synonym);
    comment_->setText(form.comment);
    key_->setText(form.key);
    description_->setText(form.description);
    method_->setText(form.method);
    use_->setChecked(form.use);
    predefined_->setChecked(form.predefined);
    restartCount_->setValue(form.restartCount);
    restartInterval_->setValue(form.restartInterval);
    const bool hasKeep = scheduleMode_->count() > 4;
    if (allowKeepSchedule && !hasKeep) {
        scheduleMode_->addItem(QStringLiteral("Не менять расписание"));
    } else if (!allowKeepSchedule && hasKeep) {
        scheduleMode_->removeItem(4);
    }
    int mode = form.scheduleMode;
    if (advancedSchedule && allowKeepSchedule) {
        mode = 4;
    } else if (mode < 0 || mode > 3) {
        mode = 0;
    }
    scheduleMode_->setCurrentIndex(mode);
    repeatSeconds_->setValue(form.repeatSeconds);
    const QTime time = QTime::fromString(form.time, QStringLiteral("HH:mm:ss"));
    if (time.isValid()) {
        time_->setTime(time);
    }
    for (int day = 0; day < 7; ++day) {
        weekDays_[day]->setChecked(form.weekDays.contains(QString::number(day + 1)));
    }
    dayOfMonth_->setValue(form.dayOfMonth < 1 ? 1 : form.dayOfMonth);
    updateScheduleRows();
}

ScheduledJobForm ScheduledJobDialog::form() const {
    ScheduledJobForm result;
    result.name = name_->text().trimmed();
    result.synonym = synonym_->text().trimmed();
    result.comment = comment_->text();
    result.key = key_->text();
    result.description = description_->text();
    result.method = method_->text().trimmed();
    result.use = use_->isChecked();
    result.predefined = predefined_->isChecked();
    result.restartCount = restartCount_->value();
    result.restartInterval = restartInterval_->value();
    result.scheduleMode = scheduleMode_->currentIndex();
    result.repeatSeconds = repeatSeconds_->value();
    result.time = time_->time().toString(QStringLiteral("HH:mm:ss"));
    result.weekDays.clear();
    for (int day = 0; day < 7; ++day) {
        if (weekDays_[day]->isChecked()) {
            result.weekDays << QString::number(day + 1);
        }
    }
    result.dayOfMonth = dayOfMonth_->value();
    return result;
}

void ScheduledJobDialog::updateScheduleRows() {
    const int mode = scheduleMode_->currentIndex();
    const auto show = [&](QWidget* field, bool visible) {
        field->setVisible(visible);
        if (QWidget* label = scheduleFields_->labelForField(field)) {
            label->setVisible(visible);
        }
    };
    show(repeatSeconds_, mode == 0);
    show(time_, mode == 1 || mode == 2 || mode == 3);
    show(weekDaysWidget_, mode == 2);
    show(dayOfMonth_, mode == 3);
}
