#include "template_dialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include "shell/chrome.h"

TemplateDialog::TemplateDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Новый макет"));
    setModal(true);
    auto* layout = new QVBoxLayout(this);
    auto* fields = new QFormLayout();
    name_ = new QLineEdit(this);
    synonym_ = new QLineEdit(this);
    comment_ = new QLineEdit(this);
    type_ = new QComboBox(this);
    type_->addItem(QStringLiteral("Табличный документ"), QStringLiteral("SpreadsheetDocument"));
    type_->addItem(QStringLiteral("Текстовый документ"), QStringLiteral("TextDocument"));
    type_->addItem(QStringLiteral("Двоичные данные"), QStringLiteral("BinaryData"));
    type_->addItem(QStringLiteral("Схема компоновки данных"),
                   QStringLiteral("DataCompositionSchema"));
    fields->addRow(QStringLiteral("Имя:"), name_);
    fields->addRow(QStringLiteral("Синоним:"), synonym_);
    fields->addRow(QStringLiteral("Комментарий:"), comment_);
    fields->addRow(QStringLiteral("Тип:"), type_);
    layout->addLayout(fields);
    hint_ = v8::shell::hintLabel(
        QStringLiteral("Табличный документ открывается в редакторе макета, остальные типы "
                       "хранят тело как есть: текст, двоичные данные и схему компоновки "
                       "конфигуратор показывает без правки."),
        this);
    hint_->setWordWrap(true);
    layout->addWidget(hint_);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

void TemplateDialog::setValues(const TemplateForm& form) {
    name_->setText(form.name);
    synonym_->setText(form.synonym);
    comment_->setText(form.comment);
    const int index = type_->findData(form.type);
    if (index >= 0) {
        type_->setCurrentIndex(index);
    }
}

TemplateForm TemplateDialog::form() const {
    TemplateForm result;
    result.name = name_->text().trimmed();
    result.synonym = synonym_->text().trimmed();
    result.comment = comment_->text();
    result.type = type_->currentData().toString();
    return result;
}

void TemplateDialog::setExternalObjectMode() {
    const int binary = type_->findData(QStringLiteral("BinaryData"));
    if (binary >= 0) {
        type_->removeItem(binary);
    }
    if (hint_ != nullptr) {
        hint_->setText(QStringLiteral("Табличный документ открывается в редакторе макета. "
                                      "Текстовый документ и схема компоновки сохраняются в "
                                      "файл без правки тела."));
    }
}
