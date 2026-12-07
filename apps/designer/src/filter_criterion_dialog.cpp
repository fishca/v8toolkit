#include "filter_criterion_dialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include "shell/chrome.h"

FilterCriterionDialog::FilterCriterionDialog(const QStringList& catalogs, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("Критерий отбора"));
    setModal(true);
    auto* layout = new QVBoxLayout(this);
    auto* fields = new QFormLayout();
    name_ = new QLineEdit(this);
    synonym_ = new QLineEdit(this);
    comment_ = new QLineEdit(this);
    type_ = new QComboBox(this);
    type_->setEditable(true);
    type_->setInsertPolicy(QComboBox::NoInsert);
    for (const QString& catalog : catalogs) {
        type_->addItem(QStringLiteral("Catalog.") + catalog);
    }
    content_ = new QLineEdit(this);
    content_->setPlaceholderText(
        QStringLiteral("Catalog.Справочник1.Attribute.РеквизитСсылка"));
    fields->addRow(QStringLiteral("Имя:"), name_);
    fields->addRow(QStringLiteral("Синоним:"), synonym_);
    fields->addRow(QStringLiteral("Комментарий:"), comment_);
    fields->addRow(QStringLiteral("Тип:"), type_);
    fields->addRow(QStringLiteral("Состав:"), content_);
    layout->addLayout(fields);
    auto* hint = v8::shell::hintLabel(
        QStringLiteral("Тип — ссылочный тип критерия, например Catalog.Справочник1. "
                       "Состав — ссылочные реквизиты через запятую, например "
                       "Catalog.Справочник1.Attribute.РеквизитСсылка. Их тип должен "
                       "совпадать с типом критерия."),
        this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

void FilterCriterionDialog::setValues(const QString& name, const QString& synonym,
                                      const QString& comment, const QString& type,
                                      const QStringList& content) {
    name_->setText(name);
    synonym_->setText(synonym);
    comment_->setText(comment);
    if (!type.isEmpty()) {
        const int index = type_->findText(type);
        if (index >= 0) {
            type_->setCurrentIndex(index);
        } else {
            type_->setEditText(type);
        }
    }
    content_->setText(content.join(QStringLiteral(", ")));
}

QString FilterCriterionDialog::name() const {
    return name_->text().trimmed();
}

QString FilterCriterionDialog::synonym() const {
    return synonym_->text().trimmed();
}

QString FilterCriterionDialog::comment() const {
    return comment_->text();
}

QString FilterCriterionDialog::type() const {
    QString value = type_->currentText().trimmed();
    if (!value.isEmpty() && !value.startsWith(QStringLiteral("Catalog.")) &&
        !value.startsWith(QStringLiteral("Справочник.")) &&
        !value.startsWith(QLatin1Char('#'))) {
        value = QStringLiteral("Catalog.") + value;
    }
    return value;
}

QStringList FilterCriterionDialog::content() const {
    QStringList result;
    for (const QString& part : content_->text().split(QStringLiteral(","), Qt::SkipEmptyParts)) {
        const QString trimmed = part.trimmed();
        if (!trimmed.isEmpty()) {
            result << trimmed;
        }
    }
    return result;
}
