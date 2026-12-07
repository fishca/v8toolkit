#include "catalog_edit_dialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QVBoxLayout>

#include "shell/chrome.h"

CatalogEditDialog::CatalogEditDialog(const QString& name, const QString& synonym,
                                     const QString& comment, const QString& objectPresentation,
                                     const QString& extendedObjectPresentation,
                                     const QString& listPresentation,
                                     const QString& extendedListPresentation,
                                     const QString& explanation, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(tr("Свойства справочника"));
    setModal(true);

    name_ = new QLineEdit(name, this);
    name_->setMaxLength(80);
    synonym_ = new QLineEdit(synonym, this);
    comment_ = new QPlainTextEdit(comment, this);
    comment_->setTabChangesFocus(true);
    comment_->setFixedHeight(56);
    objectPresentation_ = new QLineEdit(objectPresentation, this);
    extendedObjectPresentation_ = new QLineEdit(extendedObjectPresentation, this);
    listPresentation_ = new QLineEdit(listPresentation, this);
    extendedListPresentation_ = new QLineEdit(extendedListPresentation, this);
    explanation_ = new QPlainTextEdit(explanation, this);
    explanation_->setTabChangesFocus(true);
    explanation_->setFixedHeight(56);

    auto* hint = v8::shell::hintLabel(
        tr("Имя — идентификатор в конфигурации: буквы, цифры и «_», первым символом не цифра.\n"
           "Остальные поля — произвольный текст; пустое поле очищает свойство."),
        this);
    hint->setWordWrap(true);

    auto* form = new QFormLayout;
    form->addRow(tr("Имя:"), name_);
    form->addRow(tr("Синоним:"), synonym_);
    form->addRow(tr("Комментарий:"), comment_);
    form->addRow(tr("Представление объекта:"), objectPresentation_);
    form->addRow(tr("Расширенное представление объекта:"), extendedObjectPresentation_);
    form->addRow(tr("Представление списка:"), listPresentation_);
    form->addRow(tr("Расширенное представление списка:"), extendedListPresentation_);
    form->addRow(tr("Пояснение:"), explanation_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(hint);
    layout->addLayout(form);
    layout->addWidget(buttons);
    resize(560, 430);
}

QString CatalogEditDialog::name() const {
    return name_->text().trimmed();
}

QString CatalogEditDialog::synonym() const {
    return synonym_->text();
}

QString CatalogEditDialog::comment() const {
    return comment_->toPlainText();
}

QString CatalogEditDialog::objectPresentation() const {
    return objectPresentation_->text();
}

QString CatalogEditDialog::extendedObjectPresentation() const {
    return extendedObjectPresentation_->text();
}

QString CatalogEditDialog::listPresentation() const {
    return listPresentation_->text();
}

QString CatalogEditDialog::extendedListPresentation() const {
    return extendedListPresentation_->text();
}

QString CatalogEditDialog::explanation() const {
    return explanation_->toPlainText();
}
