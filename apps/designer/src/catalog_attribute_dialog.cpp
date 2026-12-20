#include "catalog_attribute_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include "shell/chrome.h"

using v8::metadata::AttributeKind;

CatalogAttributeDialog::CatalogAttributeDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Реквизит справочника"));
    auto* layout = new QVBoxLayout(this);
    form_ = new QFormLayout();

    name_ = new QLineEdit(this);
    name_->setPlaceholderText(QStringLiteral("Например, Артикул"));
    form_->addRow(QStringLiteral("Имя"), name_);

    kind_ = new QComboBox(this);
    kind_->addItem(QStringLiteral("Строка"), static_cast<int>(AttributeKind::String));
    kind_->addItem(QStringLiteral("Число"), static_cast<int>(AttributeKind::Number));
    kind_->addItem(QStringLiteral("Дата"), static_cast<int>(AttributeKind::Date));
    kind_->addItem(QStringLiteral("Булево"), static_cast<int>(AttributeKind::Boolean));
    kind_->addItem(QStringLiteral("Ссылка"), static_cast<int>(AttributeKind::Reference));
    form_->addRow(QStringLiteral("Тип"), kind_);

    target_ = new QComboBox(this);
    target_->setEnabled(false);
    form_->addRow(QStringLiteral("Справочник"), target_);

    length_ = new QSpinBox(this);
    length_->setRange(1, 1024);
    length_->setValue(20);
    form_->addRow(QStringLiteral("Длина строки"), length_);

    digits_ = new QSpinBox(this);
    digits_->setRange(1, 38);
    digits_->setValue(10);
    form_->addRow(QStringLiteral("Всего цифр"), digits_);

    fraction_ = new QSpinBox(this);
    fraction_->setRange(0, 37);
    fraction_->setValue(2);
    form_->addRow(QStringLiteral("Дробная часть"), fraction_);

    synonym_ = new QLineEdit(this);
    synonym_->setPlaceholderText(QStringLiteral("Как реквизит называется в интерфейсе"));
    form_->addRow(QStringLiteral("Синоним"), synonym_);

    addField_ = new QCheckBox(QStringLiteral("Добавить поле ввода на форму"), this);
    addField_->setObjectName(QStringLiteral("addExternalFormFieldCheck"));
    addField_->setChecked(true);
    form_->addRow(QString(), addField_);
    form_->setRowVisible(addField_, false);

    comment_ = new QPlainTextEdit(this);
    comment_->setFixedHeight(56);
    form_->addRow(QStringLiteral("Комментарий"), comment_);

    layout->addLayout(form_);
    hint_ = v8::shell::label(
        QStringLiteral("Реквизит меняет таблицу справочника, поэтому правка пишется в "
                       "неприменённую конфигурацию. Нажмите «Обновить БД» — конфигуратор "
                       "применит её сам, без установленной 1С."),
        v8::shell::LabelRole::Hint, this);
    hint_->setObjectName(QStringLiteral("contentHint"));
    hint_->setWordWrap(true);
    hint_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(hint_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Записать"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("Отмена"));
    connect(buttons, &QDialogButtonBox::accepted, this, [this] { accept(); });
    connect(buttons, &QDialogButtonBox::rejected, this, [this] { reject(); });
    layout->addWidget(buttons);

    connect(kind_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { updateTypeFields(); });
    updateTypeFields();
    resize(460, 420);
}

void CatalogAttributeDialog::updateTypeFields() {
    const auto kind = static_cast<AttributeKind>(kind_->currentData().toInt());
    const bool isString = kind == AttributeKind::String;
    const bool isNumber = kind == AttributeKind::Number;
    length_->setEnabled(isString);
    digits_->setEnabled(isNumber);
    fraction_->setEnabled(isNumber);
    target_->setEnabled(kind == AttributeKind::Reference);
}

void CatalogAttributeDialog::setReferenceTargets(const QStringList& names) {
    const QString current = target_->currentText();
    target_->clear();
    target_->addItems(names);
    if (!current.isEmpty()) {
        target_->setCurrentText(current);
    }
}

void CatalogAttributeDialog::setExternalObjectMode(const QString& kindTitle) {
    setWindowTitle(QStringLiteral("Реквизит: %1").arg(kindTitle));
    const int reference = kind_->findData(static_cast<int>(AttributeKind::Reference));
    if (reference >= 0) {
        kind_->removeItem(reference);
    }
    form_->setRowVisible(target_, false);
    hint_->setText(QStringLiteral("Реквизит внешнего объекта пишется прямо в файл "
                                  ".epf/.erf без преобразования конфигурации."));
    updateTypeFields();
}

void CatalogAttributeDialog::setExternalTabularAttributeMode(const QString& kindTitle,
                                                              const QString& tabularName) {
    setExternalObjectMode(kindTitle);
    setWindowTitle(QStringLiteral("Реквизит табличной части: %1").arg(tabularName));
    hint_->setText(QStringLiteral("Реквизит табличной части внешнего объекта пишется прямо в "
                                  "файл .epf/.erf без преобразования конфигурации."));
}

void CatalogAttributeDialog::setExternalFormAttributeMode(const QString& formName) {
    setWindowTitle(QStringLiteral("Реквизит формы: %1").arg(formName));
    const int reference = kind_->findData(static_cast<int>(AttributeKind::Reference));
    if (reference >= 0) {
        kind_->removeItem(reference);
    }
    form_->setRowVisible(target_, false);
    form_->setRowVisible(comment_, false);
    form_->setRowVisible(addField_, true);
    hint_->setText(QStringLiteral("Реквизит формы пишется прямо в управляемую форму файла "
                                  ".epf/.erf. Вместе с ним можно сразу создать поле ввода, "
                                  "привязанное к этому реквизиту."));
    updateTypeFields();
}

void CatalogAttributeDialog::setExisting(const QString& name, AttributeKind kind, int length,
                                         int digits, int fraction, const QString& synonym,
                                         const QString& comment, const QString& referenceName) {
    setWindowTitle(QStringLiteral("Свойства реквизита"));
    name_->setText(name);
    kind_->setCurrentIndex(kind_->findData(static_cast<int>(kind)));
    length_->setValue(length > 0 ? length : 20);
    digits_->setValue(digits > 0 ? digits : 10);
    fraction_->setValue(fraction);
    synonym_->setText(synonym);
    comment_->setPlainText(comment);
    if (!referenceName.isEmpty()) {
        const int index = target_->findText(referenceName);
        if (index >= 0) {
            target_->setCurrentIndex(index);
        } else {
            target_->addItem(referenceName);
            target_->setCurrentText(referenceName);
        }
    }
    updateTypeFields();
}

QString CatalogAttributeDialog::name() const {
    return name_->text().trimmed();
}

QString CatalogAttributeDialog::synonym() const {
    return synonym_->text().trimmed();
}

QString CatalogAttributeDialog::comment() const {
    return comment_->toPlainText();
}

AttributeKind CatalogAttributeDialog::kind() const {
    return static_cast<AttributeKind>(kind_->currentData().toInt());
}

int CatalogAttributeDialog::length() const {
    return length_->value();
}

int CatalogAttributeDialog::digits() const {
    return digits_->value();
}

int CatalogAttributeDialog::fraction() const {
    return fraction_->value();
}

QString CatalogAttributeDialog::referenceName() const {
    return target_->currentText().trimmed();
}

bool CatalogAttributeDialog::addField() const {
    return addField_ != nullptr && addField_->isChecked();
}

void CatalogAttributeDialog::accept() {
    const QString attributeName = name();
    if (attributeName.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Имя реквизита"),
                             QStringLiteral("Имя не может быть пустым."));
        return;
    }
    if (kind() == AttributeKind::Reference && target_->currentText().trimmed().isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Тип ссылки"),
                             QStringLiteral("Выберите справочник для ссылки."));
        return;
    }
    if (kind() == AttributeKind::Number && fraction() >= digits()) {
        QMessageBox::warning(this, QStringLiteral("Тип числа"),
                             QStringLiteral("Дробная часть должна быть меньше общего числа цифр."));
        return;
    }
    QDialog::accept();
}
