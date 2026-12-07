#include "common_attribute_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QVBoxLayout>

#include "shell/chrome.h"

CommonAttributeDialog::CommonAttributeDialog(const QStringList& catalogs, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Общий реквизит"));
    setModal(true);
    auto* layout = new QVBoxLayout(this);
    auto* fields = new QFormLayout();
    name_ = new QLineEdit(this);
    synonym_ = new QLineEdit(this);
    comment_ = new QLineEdit(this);
    kind_ = new QComboBox(this);
    kind_->addItem(QStringLiteral("Строка"), 0);
    kind_->addItem(QStringLiteral("Число"), 1);
    kind_->addItem(QStringLiteral("Дата"), 2);
    kind_->addItem(QStringLiteral("Булево"), 3);
    kind_->addItem(QStringLiteral("Ссылка"), 4);
    length_ = new QSpinBox(this);
    length_->setRange(0, 100000);
    length_->setValue(50);
    digits_ = new QSpinBox(this);
    digits_->setRange(1, 38);
    digits_->setValue(10);
    fraction_ = new QSpinBox(this);
    fraction_->setRange(0, 10);
    fraction_->setValue(2);
    autoUse_ = new QCheckBox(QStringLiteral("Использовать автоматически"), this);
    autoUse_->setChecked(true);
    reference_ = new QComboBox(this);
    reference_->addItems(catalogs);
    content_ = new QLineEdit(this);
    content_->setPlaceholderText(QStringLiteral("Справочник1, Справочник2"));
    fields->addRow(QStringLiteral("Имя:"), name_);
    fields->addRow(QStringLiteral("Синоним:"), synonym_);
    fields->addRow(QStringLiteral("Комментарий:"), comment_);
    fields->addRow(QStringLiteral("Тип:"), kind_);
    fields->addRow(QStringLiteral("Длина строки:"), length_);
    fields->addRow(QStringLiteral("Цифры:"), digits_);
    fields->addRow(QStringLiteral("Дробная часть:"), fraction_);
    fields->addRow(QStringLiteral("Справочник:"), reference_);
    fields->addRow(QStringLiteral("Состав (справочники):"), content_);
    fields->addRow(QString(), autoUse_);
    layout->addLayout(fields);
    auto* hint = v8::shell::label(
        QStringLiteral("Состав — справочники, в таблицы которых добавляется реквизит. "
                       "Табличные части и отдельные реквизиты объектов в этом срезе не "
                       "поддерживаются."),
        v8::shell::LabelRole::Hint, this);
    hint->setWordWrap(true);
    hint->setObjectName(QStringLiteral("contentHint"));
    layout->addWidget(hint);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    connect(kind_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this] { updateEnabled(); });
    updateEnabled();
}

void CommonAttributeDialog::updateEnabled() {
    const int kind = this->kind();
    length_->setEnabled(kind == 0);
    digits_->setEnabled(kind == 1);
    fraction_->setEnabled(kind == 1);
    reference_->setEnabled(kind == 4);
}

void CommonAttributeDialog::setValues(const QString& name, const QString& synonym,
                                      const QString& comment, int kind, int length, int digits,
                                      int fraction, bool autoUse, const QString& reference,
                                      const QStringList& content) {
    name_->setText(name);
    synonym_->setText(synonym);
    comment_->setText(comment);
    kind_->setCurrentIndex(kind > 4 || kind < 0 ? 0 : kind);
    length_->setValue(length);
    digits_->setValue(digits <= 0 ? 10 : digits);
    fraction_->setValue(fraction <= 0 ? 2 : fraction);
    autoUse_->setChecked(autoUse);
    const int index = reference_->findText(reference);
    if (index >= 0) {
        reference_->setCurrentIndex(index);
    }
    content_->setText(content.join(QStringLiteral(", ")));
    updateEnabled();
}

void CommonAttributeDialog::setEditMode(bool edit) {
    name_->setReadOnly(!edit);
}

QString CommonAttributeDialog::name() const {
    return name_->text().trimmed();
}

QString CommonAttributeDialog::synonym() const {
    return synonym_->text().trimmed();
}

QString CommonAttributeDialog::comment() const {
    return comment_->text();
}

int CommonAttributeDialog::kind() const {
    return kind_->currentData().toInt();
}

int CommonAttributeDialog::length() const {
    return length_->value();
}

int CommonAttributeDialog::digits() const {
    return digits_->value();
}

int CommonAttributeDialog::fraction() const {
    return fraction_->value();
}

bool CommonAttributeDialog::autoUse() const {
    return autoUse_->isChecked();
}

QString CommonAttributeDialog::reference() const {
    return reference_->currentText();
}

QStringList CommonAttributeDialog::content() const {
    QStringList result;
    for (const QString& part : content_->text().split(QStringLiteral(","), Qt::SkipEmptyParts)) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty()) {
            result << trimmed;
        }
    }
    return result;
}
