#pragma once

#include <QDialog>
#include <QString>

class QLineEdit;

/// Диалог команды управляемой формы внешнего объекта: имя, синоним и
/// процедура-обработчик в модуле формы.  Кнопки ссылаются на команду по
/// номеру, поэтому переименование команды не ломает уже созданные кнопки.
class FormCommandDialog final : public QDialog {
public:
    explicit FormCommandDialog(QWidget* parent = nullptr);
    FormCommandDialog(const QString& name, const QString& synonym, const QString& action,
                      QWidget* parent = nullptr);

    void setValues(const QString& name, const QString& synonym, const QString& action);

    QString commandName() const;
    QString commandSynonym() const;
    QString commandAction() const;

private:
    void accept() override;

    QLineEdit* name_ = nullptr;
    QLineEdit* synonym_ = nullptr;
    QLineEdit* action_ = nullptr;
};
