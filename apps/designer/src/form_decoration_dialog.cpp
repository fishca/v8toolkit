#include "form_decoration_dialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include "shell/chrome.h"

FormDecorationDialog::FormDecorationDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Новая надпись"));
    setModal(true);
    resize(460, 190);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* hint = v8::shell::hintLabel(
        QStringLiteral("Надпись пишется в форму из базы там же, где выбрана группа: "
                       "внутрь группы или страницы, иначе на верхний уровень формы."),
        this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* form = new QFormLayout();
    form->setSpacing(6);
    name_ = new QLineEdit(this);
    name_->setPlaceholderText(QStringLiteral("НадписьЗаголовок"));
    title_ = new QLineEdit(this);
    title_->setPlaceholderText(QStringLiteral("Заголовок"));
    form->addRow(QStringLiteral("Имя"), name_);
    form->addRow(QStringLiteral("Текст"), title_);
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    // Заголовок по умолчанию повторяет имя: пустая надпись в 1С — обычное
    // дело, но подсказка в диалоге не должна оставаться пустой.
    connect(name_, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (title_->text().trimmed().isEmpty()) {
            title_->setPlaceholderText(text.trimmed().isEmpty()
                                           ? QStringLiteral("Заголовок")
                                           : text.trimmed());
        }
    });
    name_->setFocus();
}

QString FormDecorationDialog::decorationName() const {
    return name_->text().trimmed();
}

QString FormDecorationDialog::decorationTitle() const {
    return title_->text().trimmed();
}
