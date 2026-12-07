#include "session_parameter_dialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QVBoxLayout>

#include "shell/chrome.h"

SessionParameterDialog::SessionParameterDialog(const QStringList& catalogs, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Параметр сеанса"));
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
    digits_ = new QSpinBox(this);
    digits_->setRange(1, 38);
    digits_->setValue(10);
    fraction_ = new QSpinBox(this);
    fraction_->setRange(0, 10);
    fraction_->setValue(2);
    reference_ = new QComboBox(this);
    reference_->addItems(catalogs);
    fields->addRow(QStringLiteral("Имя:"), name_);
    fields->addRow(QStringLiteral("Синоним:"), synonym_);
    fields->addRow(QStringLiteral("Комментарий:"), comment_);
    fields->addRow(QStringLiteral("Тип:"), kind_);
    fields->addRow(QStringLiteral("Цифры:"), digits_);
    fields->addRow(QStringLiteral("Дробная часть:"), fraction_);
    fields->addRow(QStringLiteral("Справочник:"), reference_);
    layout->addLayout(fields);
    auto* hint = v8::shell::label(
        QStringLiteral("Параметр сеанса хранится только в конфигурации: физической "
                       "таблицы нет, «Обновить БД» для него не требуется."),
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

void SessionParameterDialog::updateEnabled() {
    const int kind = this->kind();
    digits_->setEnabled(kind == 1);
    fraction_->setEnabled(kind == 1);
    reference_->setEnabled(kind == 4);
}

void SessionParameterDialog::setValues(const QString& name, const QString& synonym,
                                       const QString& comment, int kind, int digits, int fraction,
                                       const QString& reference) {
    name_->setText(name);
    synonym_->setText(synonym);
    comment_->setText(comment);
    kind_->setCurrentIndex(kind > 4 || kind < 0 ? 0 : kind);
    digits_->setValue(digits <= 0 ? 10 : digits);
    fraction_->setValue(fraction <= 0 ? 2 : fraction);
    const int index = reference_->findText(reference);
    if (index >= 0) {
        reference_->setCurrentIndex(index);
    }
    updateEnabled();
}

void SessionParameterDialog::setEditMode(bool edit) {
    name_->setReadOnly(!edit);
}

QString SessionParameterDialog::name() const {
    return name_->text().trimmed();
}

QString SessionParameterDialog::synonym() const {
    return synonym_->text().trimmed();
}

QString SessionParameterDialog::comment() const {
    return comment_->text();
}

int SessionParameterDialog::kind() const {
    return kind_->currentData().toInt();
}

int SessionParameterDialog::digits() const {
    return digits_->value();
}

int SessionParameterDialog::fraction() const {
    return fraction_->value();
}

QString SessionParameterDialog::reference() const {
    return reference_->currentText();
}
