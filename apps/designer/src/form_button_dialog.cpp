#include "form_button_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include "shell/chrome.h"

FormButtonDialog::FormButtonDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Новая кнопка"));
    setModal(true);
    resize(460, 210);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* hint = v8::shell::hintLabel(
        QStringLiteral("Кнопка добавляется в выбранную группу или командную панель. Пока доступны "
                       "стандартные команды формы; собственная команда — "
                       "следующий шаг."),
        this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* form = new QFormLayout();
    form->setSpacing(6);
    name_ = new QLineEdit(this);
    name_->setPlaceholderText(QStringLiteral("КнопкаЗаписать"));
    title_ = new QLineEdit(this);
    title_->setPlaceholderText(QStringLiteral("Записать"));
    command_ = new QComboBox(this);
    command_->addItem(QStringLiteral("Записать"), QStringLiteral("Form.StandardCommand.Write"));
    command_->addItem(QStringLiteral("Записать и закрыть"),
                      QStringLiteral("Form.StandardCommand.WriteAndClose"));
    command_->addItem(QStringLiteral("Создать"), QStringLiteral("Form.StandardCommand.Create"));
    command_->addItem(QStringLiteral("Печать"), QStringLiteral("Form.StandardCommand.Print"));
    command_->addItem(QStringLiteral("Справка"), QStringLiteral("Form.StandardCommand.Help"));
    defaultButton_ = new QCheckBox(QStringLiteral("Кнопка по умолчанию"), this);
    form->addRow(QStringLiteral("Имя"), name_);
    form->addRow(QStringLiteral("Заголовок"), title_);
    form->addRow(QStringLiteral("Команда"), command_);
    form->addRow(QString(), defaultButton_);
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    name_->setFocus();
}

QString FormButtonDialog::buttonName() const {
    return name_->text().trimmed();
}

QString FormButtonDialog::buttonTitle() const {
    return title_->text().trimmed();
}

QString FormButtonDialog::commandName() const {
    return command_->currentData().toString();
}

bool FormButtonDialog::defaultButton() const {
    return defaultButton_ != nullptr && defaultButton_->isChecked();
}
