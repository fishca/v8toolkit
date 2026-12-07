#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>
#include <QVector>

class QComboBox;
class QLineEdit;
class QTableWidget;
class QWidget;

/// Одно поле регистра накопления в диалоге создания: вид (`Dimension` /
/// `Resource`), имя и тип текстом.
struct AccumulationRegisterFieldForm {
    QString kind;
    QString name;
    QString type;
};

struct AccumulationRegisterForm {
    QString name;
    QString synonym;
    QString comment;
    /// `Balance` (остатки) или `Turnovers` (обороты).
    QString kind;
    /// Документ-регистратор: платформа не принимает регистр без него.
    QString recorder;
    QVector<AccumulationRegisterFieldForm> fields;
};

/// Диалог создания регистра накопления: вид, документ-регистратор и поля сразу,
/// потому что платформа не принимает регистр без ресурсов и без документа,
/// который записывает движения (ADR-0119).
class AccumulationRegisterDialog : public QDialog {
public:
    explicit AccumulationRegisterDialog(QWidget* parent = nullptr);

    /// Список документов конфигурации для выбора регистратора.
    void setDocuments(const QStringList& documents);

    void setValues(const AccumulationRegisterForm& form);
    AccumulationRegisterForm form() const;

private:
    void addFieldRow(const AccumulationRegisterFieldForm& field);
    void removeSelectedField();

    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    QComboBox* kind_ = nullptr;
    QComboBox* recorder_ = nullptr;
    QTableWidget* fields_ = nullptr;
};
