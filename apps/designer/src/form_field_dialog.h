#pragma once

#include <QDialog>
#include <QString>

class QLineEdit;

/// Диалог нового поля управляемой формы: имя, заголовок и DataPath.
/// Минимальный набор — остальные свойства 1С подставит по умолчанию.
class FormFieldDialog final : public QDialog {
public:
    explicit FormFieldDialog(QWidget* parent = nullptr);

    QString fieldName() const;
    QString fieldTitle() const;
    QString dataPath() const;

private:
    QLineEdit* name_ = nullptr;
    QLineEdit* title_ = nullptr;
    QLineEdit* dataPath_ = nullptr;
};
