#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLineEdit;
class QSpinBox;
class QTimeEdit;

/// Поля диалога регламентного задания.  Расписание задаётся режимом:
/// 0 — каждые N секунд, 1 — ежедневно в HH:MM, 2 — по дням недели,
/// 3 — ежемесячно, 4 — не менять (для сложного существующего расписания).
struct ScheduledJobForm {
    QString name;
    QString synonym;
    QString comment;
    QString key;
    QString description;
    QString method;
    bool use = true;
    bool predefined = false;
    int restartCount = 0;
    int restartInterval = 0;
    int scheduleMode = 0;
    int repeatSeconds = 1800;
    QString time = QStringLiteral("00:00:00");
    QStringList weekDays;
    int dayOfMonth = 1;
};

/// Диалог регламентного задания: имя, синоним, комментарий, метод общего
/// модуля, флаги, счётчики повторов и простое расписание.
class ScheduledJobDialog : public QDialog {
public:
    explicit ScheduledJobDialog(QWidget* parent = nullptr);

    /// `allowKeepSchedule` добавляет режим «не менять»; `advancedSchedule`
    /// выбирает его по умолчанию, если расписание не сводится к пресету.
    void setValues(const ScheduledJobForm& form, bool allowKeepSchedule, bool advancedSchedule);
    ScheduledJobForm form() const;

private:
    void updateScheduleRows();

    QFormLayout* fields_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    QLineEdit* key_ = nullptr;
    QLineEdit* description_ = nullptr;
    QLineEdit* method_ = nullptr;
    QCheckBox* use_ = nullptr;
    QCheckBox* predefined_ = nullptr;
    QSpinBox* restartCount_ = nullptr;
    QSpinBox* restartInterval_ = nullptr;
    QFormLayout* scheduleFields_ = nullptr;
    QComboBox* scheduleMode_ = nullptr;
    QSpinBox* repeatSeconds_ = nullptr;
    QTimeEdit* time_ = nullptr;
    QWidget* weekDaysWidget_ = nullptr;
    QCheckBox* weekDays_[7] = {};
    QSpinBox* dayOfMonth_ = nullptr;
};
