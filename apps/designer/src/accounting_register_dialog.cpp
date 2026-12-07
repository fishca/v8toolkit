#include "accounting_register_dialog.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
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

AccountingRegisterDialog::AccountingRegisterDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Регистр бухгалтерии"));
    setModal(true);
    auto* layout = new QVBoxLayout(this);
    auto* properties = new QFormLayout();
    name_ = new QLineEdit(this);
    synonym_ = new QLineEdit(this);
    comment_ = new QLineEdit(this);
    chart_ = new QComboBox(this);
    recorder_ = new QComboBox(this);
    recorder_->setEditable(true);
    correspondence_ = new QCheckBox(QStringLiteral("Корреспонденция"), this);
    correspondence_->setObjectName(QStringLiteral("accountingRegisterCorrespondence"));
    totalsSplitting_ = new QCheckBox(QStringLiteral("Разделитель итогов"), this);
    totalsSplitting_->setObjectName(QStringLiteral("accountingRegisterTotalsSplitting"));
    dataLock_ = new QComboBox(this);
    dataLock_->addItem(QStringLiteral("Автоматический"), QStringLiteral("Automatic"));
    dataLock_->addItem(QStringLiteral("Управляемый"), QStringLiteral("Managed"));
    fullTextSearch_ = new QComboBox(this);
    fullTextSearch_->addItem(QStringLiteral("Использовать"), QStringLiteral("Use"));
    fullTextSearch_->addItem(QStringLiteral("Не использовать"), QStringLiteral("DontUse"));
    periodAdjustment_ = new QSpinBox(this);
    periodAdjustment_->setObjectName(QStringLiteral("accountingRegisterPeriodAdjustment"));
    periodAdjustment_->setRange(0, 999);
    periodAdjustment_->setValue(1);
    properties->addRow(QStringLiteral("Имя:"), name_);
    properties->addRow(QStringLiteral("Синоним:"), synonym_);
    properties->addRow(QStringLiteral("Комментарий:"), comment_);
    properties->addRow(QStringLiteral("План счетов:"), chart_);
    properties->addRow(QStringLiteral("Документ-регистратор:"), recorder_);
    properties->addRow(QString(), correspondence_);
    properties->addRow(QString(), totalsSplitting_);
    properties->addRow(QStringLiteral("Режим блокировки:"), dataLock_);
    properties->addRow(QStringLiteral("Полнотекстовый поиск:"), fullTextSearch_);
    properties->addRow(QStringLiteral("Корректировка периода:"), periodAdjustment_);
    layout->addLayout(properties);

    auto* group = new QGroupBox(QStringLiteral("Измерения и ресурсы"), this);
    auto* groupLayout = new QVBoxLayout(group);
    fields_ = new QTableWidget(0, 3, group);
    fields_->setObjectName(QStringLiteral("accountingRegisterFieldsTable"));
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
    resize(640, 560);
    // Платформа требует ресурс, поэтому сразу даём строку ресурса.
    addFieldRow({QStringLiteral("Resource"), QStringLiteral("Сумма"),
                 QStringLiteral("Число(15,2)")});
}

void AccountingRegisterDialog::setCharts(const QStringList& charts) {
    const QString current = chart_->currentText();
    chart_->clear();
    chart_->addItems(charts);
    if (!current.isEmpty() && chart_->findText(current) < 0) {
        chart_->insertItem(0, current);
    }
    chart_->setCurrentText(current);
}

void AccountingRegisterDialog::setDocuments(const QStringList& documents) {
    const QString current = recorder_->currentText();
    recorder_->clear();
    recorder_->addItems(documents);
    recorder_->setCurrentText(current);
}

void AccountingRegisterDialog::addFieldRow(const AccountingRegisterFieldForm& field) {
    const int row = fields_->rowCount();
    fields_->insertRow(row);
    const QString kind = field.kind.isEmpty() ? QStringLiteral("Resource") : field.kind;
    fields_->setCellWidget(row, 0, kindEditor(kind, fields_));
    auto* name = new QTableWidgetItem(field.name);
    auto* type = new QTableWidgetItem(field.type.isEmpty() ? QStringLiteral("Число(15,2)")
                                                          : field.type);
    fields_->setItem(row, 1, name);
    fields_->setItem(row, 2, type);
}

void AccountingRegisterDialog::removeSelectedField() {
    const int row = fields_->currentRow();
    if (row >= 0) {
        fields_->removeRow(row);
    }
}

void AccountingRegisterDialog::setValues(const AccountingRegisterForm& form) {
    name_->setText(form.name);
    synonym_->setText(form.synonym);
    comment_->setText(form.comment);
    if (!form.chart.isEmpty()) {
        chart_->setCurrentText(form.chart);
    }
    if (!form.recorder.isEmpty()) {
        recorder_->setCurrentText(form.recorder);
    }
    correspondence_->setChecked(form.correspondence);
    totalsSplitting_->setChecked(form.totalsSplitting);
    const int lockIndex = dataLock_->findData(form.dataLock);
    dataLock_->setCurrentIndex(lockIndex < 0 ? 0 : lockIndex);
    const int searchIndex = fullTextSearch_->findData(form.fullTextSearch);
    fullTextSearch_->setCurrentIndex(searchIndex < 0 ? 0 : searchIndex);
    periodAdjustment_->setValue(form.periodAdjustment);
    fields_->setRowCount(0);
    for (const AccountingRegisterFieldForm& field : form.fields) {
        addFieldRow(field);
    }
}

AccountingRegisterForm AccountingRegisterDialog::form() const {
    AccountingRegisterForm result;
    result.name = name_->text().trimmed();
    result.synonym = synonym_->text().trimmed();
    result.comment = comment_->text().trimmed();
    result.chart = chart_->currentText().trimmed();
    result.recorder = recorder_->currentText().trimmed();
    result.correspondence = correspondence_->isChecked();
    result.totalsSplitting = totalsSplitting_->isChecked();
    result.dataLock = dataLock_->currentData().toString();
    result.fullTextSearch = fullTextSearch_->currentData().toString();
    result.periodAdjustment = periodAdjustment_->value();
    for (int row = 0; row < fields_->rowCount(); ++row) {
        AccountingRegisterFieldForm field;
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
