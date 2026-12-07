#include "information_register_dialog.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {

QWidget* kindEditor(const QString& kind, QWidget* parent) {
    auto* combo = new QComboBox(parent);
    combo->addItem(QStringLiteral("Измерение"), QStringLiteral("Dimension"));
    combo->addItem(QStringLiteral("Ресурс"), QStringLiteral("Resource"));
    const int index = combo->findData(kind);
    combo->setCurrentIndex(index < 0 ? 0 : index);
    return combo;
}

} // namespace

InformationRegisterDialog::InformationRegisterDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Регистр сведений"));
    setModal(true);
    auto* layout = new QVBoxLayout(this);
    auto* properties = new QFormLayout();
    name_ = new QLineEdit(this);
    synonym_ = new QLineEdit(this);
    comment_ = new QLineEdit(this);
    periodicity_ = new QComboBox(this);
    periodicity_->addItem(QStringLiteral("Непериодический"), QStringLiteral("Nonperiodical"));
    periodicity_->addItem(QStringLiteral("По дню"), QStringLiteral("Day"));
    periodicity_->addItem(QStringLiteral("По месяцу"), QStringLiteral("Month"));
    periodicity_->addItem(QStringLiteral("По кварталу"), QStringLiteral("Quarter"));
    periodicity_->addItem(QStringLiteral("По году"), QStringLiteral("Year"));
    properties->addRow(QStringLiteral("Имя:"), name_);
    properties->addRow(QStringLiteral("Синоним:"), synonym_);
    properties->addRow(QStringLiteral("Комментарий:"), comment_);
    properties->addRow(QStringLiteral("Периодичность:"), periodicity_);
    layout->addLayout(properties);

    auto* group = new QGroupBox(QStringLiteral("Измерения и ресурсы"), this);
    auto* groupLayout = new QVBoxLayout(group);
    fields_ = new QTableWidget(0, 3, group);
    fields_->setObjectName(QStringLiteral("registerFieldsTable"));
    fields_->setHorizontalHeaderLabels(
        {QStringLiteral("Вид"), QStringLiteral("Имя"), QStringLiteral("Тип")});
    fields_->horizontalHeader()->setStretchLastSection(true);
    fields_->verticalHeader()->setVisible(false);
    fields_->setSelectionBehavior(QAbstractItemView::SelectRows);
    fields_->setSelectionMode(QAbstractItemView::SingleSelection);
    groupLayout->addWidget(fields_);
    auto* buttons = new QHBoxLayout();
    auto* add = new QPushButton(QStringLiteral("Добавить поле"), group);
    auto* remove = new QPushButton(QStringLiteral("Удалить поле"), group);
    buttons->addWidget(add);
    buttons->addWidget(remove);
    buttons->addStretch();
    groupLayout->addLayout(buttons);
    connect(add, &QPushButton::clicked, this, [this] { addFieldRow({}); });
    connect(remove, &QPushButton::clicked, this, [this] { removeSelectedField(); });
    layout->addWidget(group);

    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(box);
    resize(560, 420);
    // Платформа требует хотя бы одно поле, поэтому сразу даём строку.
    addFieldRow({QStringLiteral("Dimension"), QStringLiteral("Измерение"), QStringLiteral("Строка(20)"),
                 {}});
}

void InformationRegisterDialog::addFieldRow(const InformationRegisterFieldForm& field) {
    const int row = fields_->rowCount();
    fields_->insertRow(row);
    const QString kind = field.kind.isEmpty() ? QStringLiteral("Dimension") : field.kind;
    fields_->setCellWidget(row, 0, kindEditor(kind, fields_));
    auto* name = new QTableWidgetItem(field.name);
    auto* type = new QTableWidgetItem(field.type.isEmpty() ? QStringLiteral("Строка(20)")
                                                           : field.type);
    fields_->setItem(row, 1, name);
    fields_->setItem(row, 2, type);
    if (field.synonym.isEmpty()) {
        fields_->item(row, 1)->setToolTip(QStringLiteral("Синоним совпадает с именем"));
    }
}

void InformationRegisterDialog::removeSelectedField() {
    const int row = fields_->currentRow();
    if (row >= 0) {
        fields_->removeRow(row);
    }
}

void InformationRegisterDialog::setValues(const InformationRegisterForm& form) {
    name_->setText(form.name);
    synonym_->setText(form.synonym);
    comment_->setText(form.comment);
    const int index = periodicity_->findData(form.periodicity);
    periodicity_->setCurrentIndex(index < 0 ? 0 : index);
    fields_->setRowCount(0);
    for (const InformationRegisterFieldForm& field : form.fields) {
        addFieldRow(field);
    }
}

InformationRegisterForm InformationRegisterDialog::form() const {
    InformationRegisterForm result;
    result.name = name_->text().trimmed();
    result.synonym = synonym_->text().trimmed();
    result.comment = comment_->text().trimmed();
    result.periodicity = periodicity_->currentData().toString();
    for (int row = 0; row < fields_->rowCount(); ++row) {
        InformationRegisterFieldForm field;
        if (auto* combo = qobject_cast<QComboBox*>(fields_->cellWidget(row, 0))) {
            field.kind = combo->currentData().toString();
        }
        if (const QTableWidgetItem* item = fields_->item(row, 1)) {
            field.name = item->text().trimmed();
        }
        if (const QTableWidgetItem* item = fields_->item(row, 2)) {
            field.type = item->text().trimmed();
        }
        result.fields.push_back(field);
    }
    return result;
}
