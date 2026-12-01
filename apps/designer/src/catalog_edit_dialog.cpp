#include "catalog_edit_dialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QVBoxLayout>

CatalogEditDialog::CatalogEditDialog(const QString& name, const QString& synonym,
                                     const QString& comment, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(tr("Свойства справочника"));
    setModal(true);

    name_ = new QLineEdit(name, this);
    name_->setMaxLength(80);
    synonym_ = new QLineEdit(synonym, this);
    comment_ = new QPlainTextEdit(comment, this);
    comment_->setTabChangesFocus(true);
    comment_->setFixedHeight(72);

    auto* hint = new QLabel(
        tr("Имя — идентификатор в конфигурации: буквы, цифры и «_», первым символом не цифра.\n"
           "Синоним и комментарий — произвольный текст; пустое поле очищает свойство."),
        this);
    hint->setWordWrap(true);

    auto* form = new QFormLayout;
    form->addRow(tr("Имя:"), name_);
    form->addRow(tr("Синоним:"), synonym_);
    form->addRow(tr("Комментарий:"), comment_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(hint);
    layout->addLayout(form);
    layout->addWidget(buttons);
    resize(460, 260);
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
