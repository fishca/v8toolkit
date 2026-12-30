#include "form_command_dialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QVBoxLayout>

#include "shell/chrome.h"

FormCommandDialog::FormCommandDialog(QWidget* parent)
    : FormCommandDialog(Mode::Edit, parent) {}

FormCommandDialog::FormCommandDialog(Mode mode, QWidget* parent)
    : QDialog(parent), mode_(mode) {
    const bool creating = mode_ == Mode::Create;
    setWindowTitle(creating ? QStringLiteral("Новая команда")
                            : QStringLiteral("Команда формы"));
    setModal(true);
    resize(460, 250);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* hint = v8::shell::hintLabel(
        creating
            ? QStringLiteral("Новая команда формы вызывает процедуру модуля формы. Пустые "
                             "синоним и обработчик получат имя команды; для нового "
                             "обработчика в модуль дописывается заготовка процедуры.")
            : QStringLiteral("Команда формы вызывает процедуру модуля формы. Переименование "
                             "безопасно: кнопки ссылаются на команду по номеру. Для нового "
                             "обработчика в модуль дописывается заготовка процедуры."),
        this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* form = new QFormLayout();
    form->setSpacing(6);
    name_ = new QLineEdit(this);
    name_->setObjectName(QStringLiteral("formCommandName"));
    name_->setPlaceholderText(QStringLiteral("Например, Заполнить"));
    form->addRow(QStringLiteral("Имя:"), name_);
    synonym_ = new QLineEdit(this);
    synonym_->setObjectName(QStringLiteral("formCommandSynonym"));
    synonym_->setPlaceholderText(QStringLiteral("Как команда называется в интерфейсе"));
    form->addRow(QStringLiteral("Синоним:"), synonym_);
    action_ = new QLineEdit(this);
    action_->setObjectName(QStringLiteral("formCommandAction"));
    action_->setPlaceholderText(creating ? QStringLiteral("Пусто — имя команды")
                                         : QStringLiteral("Имя процедуры в модуле формы"));
    form->addRow(QStringLiteral("Обработчик:"), action_);
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(creating ? QStringLiteral("Добавить")
                                                            : QStringLiteral("Записать"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("Отмена"));
    connect(buttons, &QDialogButtonBox::accepted, this, [this] { accept(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

FormCommandDialog::FormCommandDialog(const QString& name, const QString& synonym,
                                     const QString& action, QWidget* parent)
    : FormCommandDialog(Mode::Edit, parent) {
    setValues(name, synonym, action);
}

void FormCommandDialog::setValues(const QString& name, const QString& synonym,
                                  const QString& action) {
    name_->setText(name);
    synonym_->setText(synonym);
    action_->setText(action);
}

QString FormCommandDialog::commandName() const {
    return name_->text().trimmed();
}

QString FormCommandDialog::commandSynonym() const {
    return synonym_->text().trimmed();
}

QString FormCommandDialog::commandAction() const {
    return action_->text().trimmed();
}

void FormCommandDialog::accept() {
    if (commandName().isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Команда формы"),
                             QStringLiteral("Имя команды не может быть пустым."));
        return;
    }
    if (mode_ != Mode::Create && commandAction().isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Команда формы"),
                             QStringLiteral("Укажите имя процедуры-обработчика."));
        return;
    }
    QDialog::accept();
}
