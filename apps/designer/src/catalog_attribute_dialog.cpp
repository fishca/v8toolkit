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
#include <QRegularExpression>
#include <QUuid>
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

    unknownType_ = new QLabel(this);
    unknownType_->setObjectName(QStringLiteral("externalFormAttributeTypeText"));
    unknownType_->setWordWrap(true);
    unknownType_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form_->addRow(QStringLiteral("Исходный тип"), unknownType_);
    form_->setRowVisible(unknownType_, false);

    target_ = new QComboBox(this);
    target_->setEnabled(false);
    form_->addRow(QStringLiteral("Справочник"), target_);

    referenceGuids_ = new QLineEdit(this);
    referenceGuids_->setObjectName(QStringLiteral("externalReferenceGuidsEdit"));
    referenceGuids_->setPlaceholderText(
        QStringLiteral("GUID типов через запятую или точку с запятой"));
    form_->addRow(QStringLiteral("GUID типов ссылки"), referenceGuids_);
    form_->setRowVisible(referenceGuids_, false);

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
    if (typeLocked_) {
        kind_->setEnabled(false);
        length_->setEnabled(false);
        digits_->setEnabled(false);
        fraction_->setEnabled(false);
        target_->setEnabled(false);
        if (referenceGuids_ != nullptr) {
            referenceGuids_->setEnabled(false);
            form_->setRowVisible(referenceGuids_, false);
        }
        return;
    }
    const auto kind = static_cast<AttributeKind>(kind_->currentData().toInt());
    const bool isString = kind == AttributeKind::String;
    const bool isNumber = kind == AttributeKind::Number;
    const bool isReference = kind == AttributeKind::Reference;
    const bool externalReference = externalMode_ && isReference;
    length_->setEnabled(isString);
    digits_->setEnabled(isNumber);
    fraction_->setEnabled(isNumber);
    target_->setEnabled(!externalMode_ && isReference);
    if (referenceGuids_ != nullptr) {
        const bool showReferenceGuids =
            externalReference ||
            (externalFormAttribute_ && !referenceGuids_->text().trimmed().isEmpty());
        referenceGuids_->setEnabled(showReferenceGuids);
        form_->setRowVisible(referenceGuids_, showReferenceGuids);
    }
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
    // Ссылочный реквизит внешнего объекта платформа хранит набором GUID-ов
    // типов: конфигурации, из которой эти GUID-ы берутся, рядом нет, поэтому
    // пользователь вводит их сам.
    externalMode_ = true;
    form_->setRowVisible(target_, false);
    hint_->setText(QStringLiteral("Реквизит внешнего объекта пишется прямо в файл "
                                  ".epf/.erf без преобразования конфигурации. "
                                  "Для типа «Ссылка» укажите через запятую или точку с "
                                  "запятой GUID-ы типов, на которые ссылается реквизит."));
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
    form_->setRowVisible(target_, false);
    form_->setRowVisible(comment_, false);
    externalMode_ = true;
    externalFormAttribute_ = true;
    form_->setRowVisible(addField_, true);
    hint_->setText(QStringLiteral("Реквизит формы пишется прямо в управляемую форму файла "
                                  ".epf/.erf. Вместе с ним можно сразу создать поле ввода, "
                                  "привязанное к этому реквизиту. Для типа «Ссылка» укажите "
                                  "GUID-ы типов через запятую или точку с запятой."));
    updateTypeFields();
}

void CatalogAttributeDialog::setUnknownType(const QString& typeText,
                                             const QString& typePattern) {
    typeLocked_ = true;
    if (unknownType_ != nullptr) {
        unknownType_->setText(typePattern.isEmpty()
                                  ? typeText
                                  : typeText + QStringLiteral("\n") + typePattern);
        form_->setRowVisible(unknownType_, true);
    }
    const int locked = -1;
    int index = kind_->findData(locked);
    if (index < 0) {
        kind_->addItem(QStringLiteral("Неизвестный тип"), locked);
        index = kind_->findData(locked);
    }
    kind_->setCurrentIndex(index);
    updateTypeFields();
}

void CatalogAttributeDialog::setExternalFormTypeWarning(const QString& warning) {
    if (hint_ != nullptr && !warning.isEmpty()) {
        hint_->setText(hint_->text() + QStringLiteral("\n\n") + warning);
    }
}

void CatalogAttributeDialog::setExternalReferenceGuids(const QStringList& guids) {
    if (referenceGuids_ != nullptr) {
        referenceGuids_->setText(guids.join(QStringLiteral(", ")));
        updateTypeFields();
    }
}

QStringList CatalogAttributeDialog::referenceGuids() const {
    if (referenceGuids_ == nullptr) {
        return {};
    }
    const QStringList raw =
        referenceGuids_->text().split(QRegularExpression(QStringLiteral("[,;\\s]+")),
                                      Qt::SkipEmptyParts);
    QStringList result;
    for (const QString& part : raw) {
        const QString trimmed = part.trimmed();
        if (trimmed.isEmpty()) {
            continue;
        }
        const QUuid uuid = QUuid::fromString(trimmed);
        result.push_back(uuid.isNull() ? trimmed
                                       : uuid.toString(QUuid::WithoutBraces));
    }
    return result;
}

void CatalogAttributeDialog::setAddFieldOptionVisible(bool visible) {
    if (addField_ != nullptr) {
        form_->setRowVisible(addField_, externalFormAttribute_ && visible);
    }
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
    const auto validReferenceGuids = [&](const QStringList& guids) {
        for (const QString& guid : guids) {
            if (QUuid::fromString(guid).isNull()) {
                QMessageBox::warning(
                    this, QStringLiteral("Тип ссылки"),
                    QStringLiteral("Это не GUID: «%1».\n\nНужен идентификатор вида "
                                   "00000000-0000-0000-0000-000000000000.")
                        .arg(guid));
                return false;
            }
        }
        return true;
    };
    if (!typeLocked_ && kind() == AttributeKind::Reference) {
        if (externalMode_) {
            const QStringList guids = referenceGuids();
            if (guids.isEmpty()) {
                QMessageBox::warning(
                    this, QStringLiteral("Тип ссылки"),
                    QStringLiteral("Укажите хотя бы один GUID типа ссылки."));
                return;
            }
            if (!validReferenceGuids(guids)) {
                return;
            }
        } else if (target_->currentText().trimmed().isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("Тип ссылки"),
                                 QStringLiteral("Выберите справочник для ссылки."));
            return;
        }
    } else if (!typeLocked_ && externalFormAttribute_ && externalMode_ &&
               !referenceGuids_->text().trimmed().isEmpty()) {
        if (!validReferenceGuids(referenceGuids())) {
            return;
        }
    }
    if (!typeLocked_ && kind() == AttributeKind::Number && fraction() >= digits()) {
        QMessageBox::warning(this, QStringLiteral("Тип числа"),
                             QStringLiteral("Дробная часть должна быть меньше общего числа цифр."));
        return;
    }
    QDialog::accept();
}
