#pragma once

#include <QDialog>
#include <QString>

class QComboBox;
class QLineEdit;

/// Диалог новой обычной группы управляемой формы.
class FormGroupDialog final : public QDialog {
public:
    explicit FormGroupDialog(QWidget* parent = nullptr);

    QString groupName() const;
    QString groupTitle() const;
    bool horizontal() const;

private:
    QLineEdit* name_ = nullptr;
    QLineEdit* title_ = nullptr;
    QComboBox* orientation_ = nullptr;
};
