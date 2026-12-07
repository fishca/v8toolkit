#pragma once

#include <QDialog>
#include <QString>
#include <QVector>

class QComboBox;
class QLineEdit;
class QTableWidget;
class QWidget;

/// Одно поле регистра сведений в диалоге создания: вид (`Dimension` /
/// `Resource`), имя и тип текстом, как в палитре 1С.
struct InformationRegisterFieldForm {
    QString kind;
    QString name;
    QString type;
    QString synonym;
};

struct InformationRegisterForm {
    QString name;
    QString synonym;
    QString comment;
    /// Имя платформы: `Nonperiodical`, `Day`, `Month`, `Quarter`, `Year`.
    QString periodicity;
    QVector<InformationRegisterFieldForm> fields;
};

/// Диалог создания регистра сведений: реквизиты и поля сразу, потому что
/// платформа не принимает регистр без измерений и ресурсов (ADR-0118).
class InformationRegisterDialog : public QDialog {
public:
    explicit InformationRegisterDialog(QWidget* parent = nullptr);

    void setValues(const InformationRegisterForm& form);
    InformationRegisterForm form() const;

private:
    void addFieldRow(const InformationRegisterFieldForm& field);
    void removeSelectedField();

    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    QComboBox* periodicity_ = nullptr;
    QTableWidget* fields_ = nullptr;
};
