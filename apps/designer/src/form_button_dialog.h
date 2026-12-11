#pragma once

#include <QDialog>
#include <QString>

class QCheckBox;
class QComboBox;
class QLineEdit;

/// Диалог новой кнопки.  В XML-выгрузке кнопка ссылается на стандартную
/// команду формы (`Form.StandardCommand.Write`), а в форме из базы команда
/// своя: `addFormButton` создаёт её в разделе команд вместе с кнопкой
/// (ADR-0177), поэтому диалог спрашивает имя команды и обработчика.
class FormButtonDialog final : public QDialog {
public:
    /// `customCommand` — кнопка формы из базы: вместо списка стандартных
    /// команд показываются поля «Команда» и «Обработчик».
    explicit FormButtonDialog(QWidget* parent = nullptr, bool customCommand = false);

    QString buttonName() const;
    QString buttonTitle() const;
    /// Стандартная команда (XML) или пусто, если команда своя.
    QString commandName() const;
    /// Имя собственной команды формы; пусто — `<кнопка>Команда`.
    QString customCommandName() const;
    /// Имя обработчика команды; пусто — имя команды.
    QString actionName() const;
    bool defaultButton() const;

private:
    QLineEdit* name_ = nullptr;
    QLineEdit* title_ = nullptr;
    QComboBox* command_ = nullptr;
    QCheckBox* defaultButton_ = nullptr;
    QLineEdit* customCommand_ = nullptr;
    QLineEdit* action_ = nullptr;
};
