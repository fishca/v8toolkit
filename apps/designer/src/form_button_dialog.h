#pragma once

#include <QDialog>
#include <QString>

class QCheckBox;
class QComboBox;
class QLineEdit;

/// Диалог новой кнопки со стандартной командой формы.
class FormButtonDialog final : public QDialog {
public:
    explicit FormButtonDialog(QWidget* parent = nullptr);

    QString buttonName() const;
    QString buttonTitle() const;
    QString commandName() const;
    bool defaultButton() const;

private:
    QLineEdit* name_ = nullptr;
    QLineEdit* title_ = nullptr;
    QComboBox* command_ = nullptr;
    QCheckBox* defaultButton_ = nullptr;
};
