#include "exchange_plan_dialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QVBoxLayout>

#include "shell/chrome.h"

ExchangePlanDialog::ExchangePlanDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("План обмена"));
    setModal(true);
    auto* layout = new QVBoxLayout(this);
    auto* fields = new QFormLayout();
    name_ = new QLineEdit(this);
    synonym_ = new QLineEdit(this);
    comment_ = new QLineEdit(this);
    codeLength_ = new QSpinBox(this);
    codeLength_->setRange(0, 10);
    codeLength_->setValue(9);
    descriptionLength_ = new QSpinBox(this);
    descriptionLength_->setRange(0, 150);
    descriptionLength_->setValue(150);
    distributedInfoBase_ =
        new QCheckBox(QStringLiteral("Распределённая информационная база (РИБ)"), this);
    includeConfigurationExtensions_ =
        new QCheckBox(QStringLiteral("Регистрировать изменения конфигурации"), this);
    content_ = new QLineEdit(this);
    content_->setPlaceholderText(QStringLiteral("Catalog.Номенклатура, Catalog.Организации: allow"));
    fields->addRow(QStringLiteral("Имя:"), name_);
    fields->addRow(QStringLiteral("Синоним:"), synonym_);
    fields->addRow(QStringLiteral("Комментарий:"), comment_);
    fields->addRow(QStringLiteral("Длина кода:"), codeLength_);
    fields->addRow(QStringLiteral("Длина наименования:"), descriptionLength_);
    fields->addRow(QStringLiteral("Состав:"), content_);
    fields->addRow(QString(), distributedInfoBase_);
    fields->addRow(QString(), includeConfigurationExtensions_);
    layout->addLayout(fields);
    auto* hint = v8::shell::hintLabel(
        QStringLiteral("Состав — объекты через запятую: Catalog.Номенклатура, "
                       "Document.Заказ. Суффикс «: allow» включает авторегистрацию "
                       "изменений для объекта. Форматы реквизитов и форм плана в этом "
                       "срезе не редактируются."),
        this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    connect(distributedInfoBase_, &QCheckBox::toggled, this, [this] { updateEnabled(); });
    updateEnabled();
}

void ExchangePlanDialog::updateEnabled() {
    const bool distributed = distributedInfoBase_->isChecked();
    includeConfigurationExtensions_->setEnabled(distributed);
    if (!distributed) {
        includeConfigurationExtensions_->setChecked(false);
    }
}

void ExchangePlanDialog::setValues(const QString& name, const QString& synonym,
                                   const QString& comment, int codeLength,
                                   int descriptionLength, bool distributedInfoBase,
                                   bool includeConfigurationExtensions,
                                   const QStringList& content) {
    name_->setText(name);
    synonym_->setText(synonym);
    comment_->setText(comment);
    codeLength_->setValue(codeLength);
    descriptionLength_->setValue(descriptionLength);
    distributedInfoBase_->setChecked(distributedInfoBase);
    includeConfigurationExtensions_->setChecked(includeConfigurationExtensions);
    content_->setText(content.join(QStringLiteral(", ")));
    updateEnabled();
}

void ExchangePlanDialog::setEditMode(bool edit) {
    name_->setReadOnly(!edit);
}

QString ExchangePlanDialog::name() const {
    return name_->text().trimmed();
}

QString ExchangePlanDialog::synonym() const {
    return synonym_->text().trimmed();
}

QString ExchangePlanDialog::comment() const {
    return comment_->text();
}

int ExchangePlanDialog::codeLength() const {
    return codeLength_->value();
}

int ExchangePlanDialog::descriptionLength() const {
    return descriptionLength_->value();
}

bool ExchangePlanDialog::distributedInfoBase() const {
    return distributedInfoBase_->isChecked();
}

bool ExchangePlanDialog::includeConfigurationExtensions() const {
    return includeConfigurationExtensions_->isChecked();
}

QStringList ExchangePlanDialog::content() const {
    QStringList result;
    for (const QString& part : content_->text().split(QStringLiteral(","), Qt::SkipEmptyParts)) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty()) {
            result << trimmed;
        }
    }
    return result;
}
