#pragma once

#include <QDialog>
#include <QString>

class QComboBox;
class QLabel;
class QLineEdit;

/// Поля диалога нового макета: имя, синоним, комментарий и тип платформы.
struct TemplateForm {
    QString name;
    QString synonym;
    QString comment;
    /// Имя типа платформы: `SpreadsheetDocument`, `TextDocument`, …
    QString type = QStringLiteral("SpreadsheetDocument");
};

/// Диалог нового макета объекта (справочника, документа, отчёта, обработки)
/// или общего макета.  Кроме табличного документа предлагаются типы, которые
/// движок умеет писать телом: текстовый документ, двоичные данные и схема
/// компоновки.
class TemplateDialog : public QDialog {
public:
    explicit TemplateDialog(QWidget* parent = nullptr);

    void setValues(const TemplateForm& form);
    TemplateForm form() const;
    /// Режим внешнего объекта: тело нетабличного макета (текст, двоичные
    /// данные, схема компоновки) берётся из выбранного файла и пишется в
    /// .epf/.erf; BinaryData оборачивает платформа.
    void setExternalObjectMode();

private:
    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* comment_ = nullptr;
    QComboBox* type_ = nullptr;
    QLabel* hint_ = nullptr;
};
