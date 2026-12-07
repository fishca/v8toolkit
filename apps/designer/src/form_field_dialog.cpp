#include "form_field_dialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include "shell/chrome.h"

FormFieldDialog::FormFieldDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Новое поле формы"));
    setModal(true);
    resize(440, 190);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* hint = v8::shell::hintLabel(
        QStringLiteral("Поле добавляется в выбранную группу или страницу. "
                       "DataPath — реквизит объекта, например Объект.Артикул."),
        this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* form = new QFormLayout();
    form->setSpacing(6);
    name_ = new QLineEdit(this);
    name_->setPlaceholderText(QStringLiteral("Артикул"));
    title_ = new QLineEdit(this);
    title_->setPlaceholderText(QStringLiteral("Артикул"));
    dataPath_ = new QLineEdit(this);
    dataPath_->setPlaceholderText(QStringLiteral("Объект.Артикул"));
    form->addRow(QStringLiteral("Имя"), name_);
    form->addRow(QStringLiteral("Заголовок"), title_);
    form->addRow(QStringLiteral("DataPath"), dataPath_);
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    name_->setFocus();
}

QString FormFieldDialog::fieldName() const {
    return name_->text().trimmed();
}

QString FormFieldDialog::fieldTitle() const {
    return title_->text().trimmed();
}

QString FormFieldDialog::dataPath() const {
    return dataPath_->text().trimmed();
}
