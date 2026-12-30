#pragma once

#include <QDialog>
#include <QString>

class QLineEdit;

/// Диалог команды управляемой формы внешнего объекта: имя, синоним и
/// процедура-обработчик в модуле формы.  Кнопки ссылаются на команду по
/// номеру, поэтому переименование команды не ломает уже созданные кнопки.
/// В режиме `Create` диалог создаёт новую команду; пустое действие там
/// допустимо и означает имя команды.
class FormCommandDialog final : public QDialog {
public:
    enum class Mode {
        Edit,
        Create,
    };

    explicit FormCommandDialog(QWidget* parent = nullptr);
    explicit FormCommandDialog(Mode mode, QWidget* parent = nullptr);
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
    Mode mode_ = Mode::Edit;
};
