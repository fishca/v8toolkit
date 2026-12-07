#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>
#include <QVector>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QSpinBox;
class QTableWidget;

/// Поле регистра бухгалтерии в диалоге: вид (`Dimension`/`Resource`), имя и
/// тип в том же текстовом виде, что у полей регистра сведений.
struct AccountingRegisterFieldForm {
    QString kind;
    QString name;
    QString type;
};

/// Данные диалога регистра бухгалтерии (ADR-0121): настройки описателя,
/// план счетов, регистратор и поля.
struct AccountingRegisterForm {
    QString name;
    QString synonym;
    QString comment;
    QString chart;
    QString recorder;
    QString dataLock;
    QString fullTextSearch;
    bool correspondence = false;
    bool totalsSplitting = false;
    int periodAdjustment = 1;
    QVector<AccountingRegisterFieldForm> fields;
};

/// Диалог создания регистра бухгалтерии: план счетов, корреспонденция,
/// разделитель итогов, режим блокировки, поиск, длина корректировки периода,
/// документ-регистратор, измерения и ресурсы.
class AccountingRegisterDialog : public QDialog {
    Q_OBJECT

public:
    explicit AccountingRegisterDialog(QWidget* parent = nullptr);

    void setCharts(const QStringList& charts);
    void setDocuments(const QStringList& documents);
    void setValues(const AccountingRegisterForm& form);
    AccountingRegisterForm form() const;
    void addFieldRow(const AccountingRegisterFieldForm& field);
    void removeSelectedField();

private:
    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    QComboBox* chart_ = nullptr;
    QComboBox* recorder_ = nullptr;
    QCheckBox* correspondence_ = nullptr;
    QCheckBox* totalsSplitting_ = nullptr;
    QComboBox* dataLock_ = nullptr;
    QComboBox* fullTextSearch_ = nullptr;
    QSpinBox* periodAdjustment_ = nullptr;
    QTableWidget* fields_ = nullptr;
};
