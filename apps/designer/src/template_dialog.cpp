#include "template_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include "shell/chrome.h"

std::optional<v8::metadata::cf::ExternalTemplateKind> templateKindFromTypeName(
    const QString& type) {
    using Kind = v8::metadata::cf::ExternalTemplateKind;
    if (type == QStringLiteral("SpreadsheetDocument")) {
        return Kind::SpreadsheetDocument;
    }
    if (type == QStringLiteral("BinaryData")) {
        return Kind::BinaryData;
    }
    if (type == QStringLiteral("ActiveDocument")) {
        return Kind::ActiveDocument;
    }
    if (type == QStringLiteral("HTMLDocument")) {
        return Kind::HTMLDocument;
    }
    if (type == QStringLiteral("TextDocument")) {
        return Kind::TextDocument;
    }
    if (type == QStringLiteral("GraphicalSchema")) {
        return Kind::GraphicalSchema;
    }
    if (type == QStringLiteral("DataCompositionSchema")) {
        return Kind::DataCompositionSchema;
    }
    return std::nullopt;
}

TemplateDialog::TemplateDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Новый макет"));
    setModal(true);
    auto* layout = new QVBoxLayout(this);
    auto* fields = new QFormLayout();
    name_ = new QLineEdit(this);
    synonym_ = new QLineEdit(this);
    comment_ = new QLineEdit(this);
    type_ = new QComboBox(this);
    type_->setObjectName(QStringLiteral("templateTypeCombo"));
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
    noBody_ = new QCheckBox(QStringLiteral("Без тела (файл тела не запрашивать)"), this);
    noBody_->setObjectName(QStringLiteral("templateNoBodyCheckBox"));
    noBody_->setChecked(false);
    noBody_->setVisible(false);
    layout->addWidget(noBody_);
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
    connect(type_, &QComboBox::currentIndexChanged, this,
            [this](int) { updateNoBodyState(); });
}

void TemplateDialog::updateNoBodyState() {
    if (noBody_ == nullptr || type_ == nullptr) {
        return;
    }
    const bool canSkipBody =
        externalMode_ && type_->currentData().toString() != QStringLiteral("SpreadsheetDocument");
    noBody_->setEnabled(canSkipBody);
    if (!canSkipBody) {
        noBody_->setChecked(false);
    }
}

void TemplateDialog::setValues(const TemplateForm& form) {
    name_->setText(form.name);
    synonym_->setText(form.synonym);
    comment_->setText(form.comment);
    const int index = type_->findData(form.type);
    if (index >= 0) {
        type_->setCurrentIndex(index);
    }
    noBody_->setChecked(form.noBody);
    updateNoBodyState();
}

TemplateForm TemplateDialog::form() const {
    TemplateForm result;
    result.name = name_->text().trimmed();
    result.synonym = synonym_->text().trimmed();
    result.comment = comment_->text();
    result.type = type_->currentData().toString();
    result.noBody = externalMode_ && result.type != QStringLiteral("SpreadsheetDocument") &&
                    noBody_->isChecked();
    return result;
}

void TemplateDialog::setExternalObjectMode() {
    externalMode_ = true;
    // Порядок уже имеющихся типов не меняется; три платформенных типа
    // добавляются в конец списка.
    if (type_->findData(QStringLiteral("ActiveDocument")) < 0) {
        type_->addItem(QStringLiteral("Активный документ"), QStringLiteral("ActiveDocument"));
    }
    if (type_->findData(QStringLiteral("HTMLDocument")) < 0) {
        type_->addItem(QStringLiteral("HTML-документ"), QStringLiteral("HTMLDocument"));
    }
    if (type_->findData(QStringLiteral("GraphicalSchema")) < 0) {
        type_->addItem(QStringLiteral("Графическая схема"), QStringLiteral("GraphicalSchema"));
    }
    if (noBody_ != nullptr) {
        noBody_->setVisible(true);
    }
    updateNoBodyState();
    if (hint_ != nullptr) {
        hint_->setText(
            QStringLiteral("Табличный документ открывается в редакторе макета. Остальные типы "
                           "(текстовый документ, двоичные данные, схема компоновки, HTML-документ, "
                           "активный документ, графическая схема) хранят тело как есть: файл тела "
                           "выбирается при создании или макет создаётся без тела (флажок «Без "
                           "тела»)."));
    }
}
